package me.magnum.melonds.impl.emulator

import android.content.Context
import android.net.Uri
import android.net.wifi.WifiManager
import androidx.documentfile.provider.DocumentFile
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.flow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import me.magnum.melonds.MelonEmulator
import me.magnum.melonds.common.PermissionHandler
import me.magnum.melonds.common.romprocessors.RomFileProcessorFactory
import me.magnum.melonds.common.runtime.ScreenshotFrameBufferProvider
import me.magnum.melonds.domain.model.Cheat
import me.magnum.melonds.domain.model.ConsoleType
import me.magnum.melonds.domain.model.EmulatorConfiguration
import me.magnum.melonds.domain.model.MicSource
import me.magnum.melonds.domain.model.emulator.EmulatorEvent
import me.magnum.melonds.domain.model.emulator.FirmwareLaunchResult
import me.magnum.melonds.domain.model.emulator.MultiplayerEvent
import me.magnum.melonds.domain.model.emulator.RomLaunchResult
import me.magnum.melonds.domain.model.retroachievements.GameAchievementData
import me.magnum.melonds.domain.model.retroachievements.RAEvent
import me.magnum.melonds.domain.model.rom.Rom
import me.magnum.melonds.domain.model.rom.config.RomGbaSlotConfig
import me.magnum.melonds.domain.model.rom.config.RuntimeConsoleType
import me.magnum.melonds.domain.model.rom.config.RuntimeEnum
import me.magnum.melonds.domain.repositories.SettingsRepository
import me.magnum.melonds.domain.services.EmulatorManager
import me.magnum.melonds.impl.camera.DSiCameraSourceMultiplexer
import me.magnum.melonds.ui.emulator.rewind.model.RewindSaveState
import me.magnum.melonds.ui.emulator.rewind.model.RewindWindow

class AndroidEmulatorManager(
    private val context: Context,
    private val settingsRepository: SettingsRepository,
    private val sramProvider: SramProvider,
    private val screenshotFrameBufferProvider: ScreenshotFrameBufferProvider,
    private val romFileProcessorFactory: RomFileProcessorFactory,
    private val permissionHandler: PermissionHandler,
    private val cameraManager: DSiCameraSourceMultiplexer,
) : EmulatorManager {

    companion object InternalStopReason {
        private const val GBAModeNotSupported = 2
        private const val BadExceptionRegion = 3
        private const val PowerOff = 4

        private val _emulatorEvents = MutableSharedFlow<EmulatorEvent>(extraBufferCapacity = Int.MAX_VALUE)
        private val _multiplayerEvents = MutableSharedFlow<MultiplayerEvent>(extraBufferCapacity = 64)
        private val _lanState = MutableStateFlow(MultiplayerEvent.State.Idle)
        @Volatile private var emulatorStarted = false
        private val achievementsSharedFlow = MutableSharedFlow<RAEvent>(replay = 0, extraBufferCapacity = Int.MAX_VALUE)

        private val messageQueue = EmulatorMessageQueue { type, data ->
            when (type) {
                EmulatorEventType.EventRumbleStart -> _emulatorEvents.tryEmit(EmulatorEvent.RumbleStart(data.getInt()))
                EmulatorEventType.EventRumbleStop -> _emulatorEvents.tryEmit(EmulatorEvent.RumbleStop)
                EmulatorEventType.EventEmulatorStop -> getStopReason(data.getInt())?.let { _emulatorEvents.tryEmit(EmulatorEvent.Stop(it)) }
                EmulatorEventType.EventLanStateChanged -> Unit
                EmulatorEventType.EventLanOperationFailed ->
                    _multiplayerEvents.tryEmit(MultiplayerEvent.OperationFailed(MultiplayerEvent.Operation.entries[data.getInt()]))
                EmulatorEventType.EventRAAchievementPrimed -> achievementsSharedFlow.tryEmit(RAEvent.OnAchievementPrimed(data.getLong()))
                EmulatorEventType.EventRAAchievementTriggered -> achievementsSharedFlow.tryEmit(RAEvent.OnAchievementTriggered(data.getLong()))
                EmulatorEventType.EventRAAchievementUnprimed -> achievementsSharedFlow.tryEmit(RAEvent.OnAchievementUnPrimed(data.getLong()))
                EmulatorEventType.EventRAAchievementProgressUpdated -> {
                    val event = RAEvent.OnAchievementProgressUpdated(
                        achievementId = data.getLong(),
                        current = data.getInt(),
                        target = data.getInt(),
                        progress = String(ByteArray(data.getInt()).apply { data.get(this) }),
                    )
                    achievementsSharedFlow.tryEmit(event)
                }
                EmulatorEventType.EventRALeaderboardAttemptStarted -> achievementsSharedFlow.tryEmit(RAEvent.OnLeaderboardAttemptStarted(data.getLong()))
                EmulatorEventType.EventRALeaderboardAttemptUpdated -> {
                    val event = RAEvent.OnLeaderboardAttemptUpdated(
                        leaderboardId = data.getLong(),
                        formattedValue = String(ByteArray(data.getInt()).apply { data.get(this) }),
                    )
                    achievementsSharedFlow.tryEmit(event)
                }
                EmulatorEventType.EventRALeaderboardAttemptCanceled -> achievementsSharedFlow.tryEmit(RAEvent.OnLeaderboardAttemptCancelled(data.getLong()))
                EmulatorEventType.EventRALeaderboardAttemptCompleted -> {
                    val event = RAEvent.OnLeaderboardAttemptCompleted(
                        leaderboardId = data.getLong(),
                        value = data.getInt(),
                        formattedValue = String(ByteArray(data.getInt()).apply { data.get(this) }),
                    )
                    achievementsSharedFlow.tryEmit(event)
                }
            }
        }

        private fun setLanState(state: MultiplayerEvent.State) {
            _lanState.value = state
            _multiplayerEvents.tryEmit(MultiplayerEvent.StateChanged(state))
        }

        private fun syncLanState() = setLanState(MultiplayerEvent.State.entries[MelonEmulator.getLanState()])

        private fun getStopReason(internalReason: Int): EmulatorEvent.Stop.Reason? = when (internalReason) {
            GBAModeNotSupported -> EmulatorEvent.Stop.Reason.GBAModeNotSupported
            BadExceptionRegion -> EmulatorEvent.Stop.Reason.BadExceptionRegion
            PowerOff -> EmulatorEvent.Stop.Reason.PowerOff
            else -> null
        }

        // Before emulation starts, querying snapshots also pumps the LAN interface.
        private val lanPump = CoroutineScope(SupervisorJob() + Dispatchers.IO).launch {
            _lanState.collectLatest { state ->
                while (state != MultiplayerEvent.State.Idle && isActive) {
                    if (!emulatorStarted) {
                        if (state == MultiplayerEvent.State.Discovering) MelonEmulator.getLanDiscoveryList()
                        else MelonEmulator.getLanPlayerList()
                    }
                    delay(50)
                }
            }
        }
    }

    // LAN discovery/traffic relies on UDP broadcast, which Android's Wi-Fi stack filters
    // for reception unless the app holds a MulticastLock (desktop melonDS has no such filter).
    private var multicastLock: WifiManager.MulticastLock? = null

    private fun acquireMulticastLock() {
        if (multicastLock?.isHeld == true) return
        val wifi = context.applicationContext.getSystemService(Context.WIFI_SERVICE) as? WifiManager ?: return
        multicastLock = wifi.createMulticastLock("melonds-lan").also {
            it.setReferenceCounted(false)
            it.acquire()
        }
    }

    private fun releaseMulticastLock() {
        multicastLock?.let { lock ->
            if (lock.isHeld) lock.release()
        }
        multicastLock = null
    }

    init {
        CoroutineScope(SupervisorJob() + Dispatchers.IO).launch {
            _lanState.collect { state ->
                if (state == MultiplayerEvent.State.Idle) releaseMulticastLock()
                else acquireMulticastLock()
            }
        }
    }

    override val emulatorEvents: Flow<EmulatorEvent> = _emulatorEvents.asSharedFlow()
    override val multiplayerEvents: Flow<MultiplayerEvent> = _multiplayerEvents.asSharedFlow()
    override val lanState = _lanState.asStateFlow()
    override val lanLobbies: Flow<List<LanLobby>> = flow {
        while (currentCoroutineContext().isActive) {
            emit(getLanDiscoveryList())
            delay(1_000)
        }
    }.distinctUntilChanged()
    override val lanPlayers: Flow<List<LanPlayer>> = flow {
        while (currentCoroutineContext().isActive) {
            emit(getLanPlayerList())
            delay(1_000)
        }
    }.distinctUntilChanged()

    override suspend fun startLanHost(playerName: String, maxPlayers: Int): Boolean = withContext(Dispatchers.IO) {
        messageQueue.start()
        MelonEmulator.startLanHost(playerName, maxPlayers).also { syncLanState() }
    }

    override suspend fun startLanClient(playerName: String, host: String): Boolean = withContext(Dispatchers.IO) {
        messageQueue.start()
        MelonEmulator.startLanClient(playerName, host).also { syncLanState() }
    }

    override suspend fun startLanDiscovery(): Boolean = withContext(Dispatchers.IO) {
        messageQueue.start()
        MelonEmulator.startLanDiscovery().also { syncLanState() }
    }

    override suspend fun stopLanDiscovery() = withContext(Dispatchers.IO) {
        MelonEmulator.stopLanDiscovery()
        syncLanState()
    }

    override suspend fun endLanSession() = withContext(Dispatchers.IO) {
        MelonEmulator.endLanSession()
        setLanState(MultiplayerEvent.State.Idle)
    }

    override suspend fun getLanDiscoveryList(): List<LanLobby> = withContext(Dispatchers.IO) {
        MelonEmulator.getLanDiscoveryList().toList()
    }

    override suspend fun getLanPlayerList(): List<LanPlayer> = withContext(Dispatchers.IO) {
        MelonEmulator.getLanPlayerList().toList()
    }

    override suspend fun loadRom(rom: Rom, cheats: List<Cheat>): RomLaunchResult {
        return withContext(Dispatchers.IO) {
            var launched = false
            var configured = false
            try {
                if (emulatorStarted) stopEmulator()
                val fileRomDocument = DocumentFile.fromSingleUri(context, rom.uri) ?: return@withContext RomLaunchResult.LaunchFailedRomNotFound
                val fileRomProcessor = romFileProcessorFactory.getFileRomProcessorForDocument(fileRomDocument)
                val romUri = fileRomProcessor?.getRealRomUri(rom) ?: return@withContext RomLaunchResult.LaunchFailedRomNotSupported

                setupEmulator(getRomEmulatorConfiguration(rom))
                configured = true

                val sram = try {
                    sramProvider.getSramForRom(rom)
                } catch (exception: SramLoadException) {
                    return@withContext RomLaunchResult.LaunchFailedSramProblem(exception)
                }

                val gbaSlotRomConfig = rom.config.gbaSlotConfig
                val gbaSlotType = when (gbaSlotRomConfig) {
                    RomGbaSlotConfig.None -> MelonEmulator.GbaSlotType.NONE
                    is RomGbaSlotConfig.GbaRom -> MelonEmulator.GbaSlotType.GBA_ROM
                    RomGbaSlotConfig.MemoryExpansion -> MelonEmulator.GbaSlotType.MEMORY_EXPANSION
                    RomGbaSlotConfig.RumblePak -> MelonEmulator.GbaSlotType.RUMBLE_PAK
                    RomGbaSlotConfig.MotionPakHomebrew -> MelonEmulator.GbaSlotType.MOTION_PAK_HOMEBREW
                    RomGbaSlotConfig.MotionPakRetail -> MelonEmulator.GbaSlotType.MOTION_PAK_RETAIL
                }

                val loadResult = MelonEmulator.loadRom(
                    romUri = romUri,
                    sramUri = sram,
                    gbaSlotType = gbaSlotType,
                    gbaRomUri = (gbaSlotRomConfig as? RomGbaSlotConfig.GbaRom)?.romPath,
                    gbaSramUri = (gbaSlotRomConfig as? RomGbaSlotConfig.GbaRom)?.savePath
                )
                if (loadResult.isTerminal || !isActive) {
                    RomLaunchResult.LaunchFailed(loadResult)
                } else {
                    messageQueue.start()
                    MelonEmulator.setupCheats(cheats.toTypedArray())
                    MelonEmulator.startEmulation()

                    emulatorStarted = true
                    launched = true
                    RomLaunchResult.LaunchSuccessful(loadResult != MelonEmulator.LoadResult.SUCCESS_GBA_FAILED)
                }
            } finally {
                if (!launched) {
                    MelonEmulator.endLanSession()
                    setLanState(MultiplayerEvent.State.Idle)
                    if (configured) {
                        cameraManager.stopCurrentCameraSource()
                        MelonEmulator.stopEmulation()
                    }
                }
            }
        }
    }

    override suspend fun loadFirmware(consoleType: ConsoleType): FirmwareLaunchResult {
        return withContext(Dispatchers.IO) {
            var launched = false
            var configured = false
            try {
                if (emulatorStarted) stopEmulator()
                setupEmulator(getFirmwareEmulatorConfiguration(consoleType))
                configured = true
                val result = MelonEmulator.bootFirmware()
                if (result != MelonEmulator.FirmwareLoadResult.SUCCESS || !isActive) {
                    FirmwareLaunchResult.LaunchFailed(result)
                } else {
                    messageQueue.start()
                    MelonEmulator.startEmulation()
                    emulatorStarted = true
                    launched = true
                    FirmwareLaunchResult.LaunchSuccessful
                }
            } finally {
                if (!launched) {
                    MelonEmulator.endLanSession()
                    setLanState(MultiplayerEvent.State.Idle)
                    if (configured) {
                        cameraManager.stopCurrentCameraSource()
                        MelonEmulator.stopEmulation()
                    }
                }
            }
        }
    }

    override suspend fun updateRomEmulatorConfiguration(rom: Rom) {
        val configuration = getRomEmulatorConfiguration(rom)
        MelonEmulator.updateEmulatorConfiguration(configuration)
    }

    override suspend fun updateFirmwareEmulatorConfiguration(consoleType: ConsoleType) {
        val configuration = getFirmwareEmulatorConfiguration(consoleType)
        MelonEmulator.updateEmulatorConfiguration(configuration)
    }

    override suspend fun getRewindWindow(): RewindWindow {
        return MelonEmulator.getRewindWindow()
    }

    override fun getFps(): Float {
        return MelonEmulator.getFPS()
    }

    override suspend fun pauseEmulator() {
        // Backgrounding pauses emulation without explicitly ending LAN; peers may time out while paused.
        MelonEmulator.pauseEmulation()
    }

    override suspend fun resumeEmulator() {
        MelonEmulator.resumeEmulation()
    }

    override suspend fun resetEmulator() {
        endLanSession()
        MelonEmulator.resetEmulation()
    }

    override suspend fun updateCheats(cheats: List<Cheat>) {
        MelonEmulator.setupCheats(cheats.toTypedArray())
    }

    override suspend fun setupRetroAchievements(achievementData: GameAchievementData) {
        val richPresencePath = if (settingsRepository.isRetroAchievementsRichPresenceEnabled()) {
            achievementData.richPresencePatch
        } else {
            null
        }

        MelonEmulator.setupAchievements(
            achievements = achievementData.lockedAchievements.toTypedArray(),
            leaderboards = achievementData.leaderboards.toTypedArray(),
            richPresenceScript = richPresencePath,
        )
    }

    override fun unloadRetroAchievementsData() {
        MelonEmulator.unloadRetroAchievementsData()
    }

    override suspend fun loadRewindState(rewindSaveState: RewindSaveState): Boolean {
        if (isLanActive()) return false
        return MelonEmulator.loadRewindState(rewindSaveState)
    }

    override suspend fun saveState(saveStateFileUri: Uri): Boolean = withContext(Dispatchers.IO) {
        !isLanActive() && MelonEmulator.saveState(saveStateFileUri)
    }

    override suspend fun loadState(saveStateFileUri: Uri): Boolean = withContext(Dispatchers.IO) {
        !isLanActive() && MelonEmulator.loadState(saveStateFileUri)
    }

    override suspend fun takeScreenshot(): Boolean = withContext(Dispatchers.IO) {
        MelonEmulator.takeScreenshot()
    }

    override fun stopEmulator() {
        MelonEmulator.endLanSession()
        setLanState(MultiplayerEvent.State.Idle)
        MelonEmulator.stopEmulation()
        emulatorStarted = false
        cameraManager.stopCurrentCameraSource()
        messageQueue.stop()
    }

    override fun cleanEmulator() {
        MelonEmulator.endLanSession()
        setLanState(MultiplayerEvent.State.Idle)
        cameraManager.dispose()
        messageQueue.stop()
    }

    override fun observeRetroAchievementEvents(): Flow<RAEvent> {
        return achievementsSharedFlow.asSharedFlow()
    }

    private fun setupEmulator(emulatorConfiguration: EmulatorConfiguration) {
        MelonEmulator.setupEmulator(
            emulatorConfiguration = emulatorConfiguration,
            dsiCameraSource = cameraManager,
            screenshotBuffer = screenshotFrameBufferProvider.frameBuffer(),
        )
    }

    private suspend fun getRomEmulatorConfiguration(rom: Rom): EmulatorConfiguration {
        val baseConfiguration = settingsRepository.getEmulatorConfiguration()
        val mustUseCustomBios = baseConfiguration.useCustomBios || rom.config.runtimeConsoleType != RuntimeConsoleType.DEFAULT
        return baseConfiguration.copy(
            useCustomBios = mustUseCustomBios,
            showBootScreen = baseConfiguration.showBootScreen && mustUseCustomBios,
            consoleType = getRomOptionOrDefault(rom.config.runtimeConsoleType, baseConfiguration.consoleType),
            micSource = getRomOptionOrDefault(rom.config.runtimeMicSource, baseConfiguration.micSource)
        ).run { getPermissionAdjustedConfiguration(this) }
    }

    private suspend fun getFirmwareEmulatorConfiguration(consoleType: ConsoleType): EmulatorConfiguration {
        return settingsRepository.getEmulatorConfiguration().copy(
            consoleType = consoleType,
            useCustomBios = true,
            showBootScreen = true,
        ).run { getPermissionAdjustedConfiguration(this) }
    }

    private fun <T, U> getRomOptionOrDefault(romOption: T, default: U): U where T : RuntimeEnum<T, U> {
        return if (romOption.getDefault() == romOption) {
            default
        } else {
            romOption.getValue()
        }
    }

    private suspend fun getPermissionAdjustedConfiguration(originalConfiguration: EmulatorConfiguration): EmulatorConfiguration {
        if (originalConfiguration.micSource == MicSource.DEVICE) {
            if (!permissionHandler.checkPermission(android.Manifest.permission.RECORD_AUDIO)) {
                return originalConfiguration.copy(micSource = MicSource.NONE)
            }
        }

        return originalConfiguration
    }

    private fun isLanActive() = _lanState.value == MultiplayerEvent.State.Hosting || _lanState.value == MultiplayerEvent.State.Joined
}
