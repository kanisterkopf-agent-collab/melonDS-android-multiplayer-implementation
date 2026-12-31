package me.magnum.melonds.ui.multiplayer

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.MaterialTheme as MelonMaterialTheme
import androidx.compose.material3.Button
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import me.magnum.melonds.R
import me.magnum.melonds.domain.model.emulator.MultiplayerEvent

@Composable
fun MultiplayerScreen(viewModel: MultiplayerViewModel, onClose: () -> Unit) {
    val state by viewModel.state.collectAsStateWithLifecycle()
    val lobbies by viewModel.lobbies.collectAsStateWithLifecycle()
    val players by viewModel.players.collectAsStateWithLifecycle()
    val name by viewModel.playerName.collectAsStateWithLifecycle()
    val count by viewModel.maxPlayers.collectAsStateWithLifecycle()
    val host by viewModel.hostAddress.collectAsStateWithLifecycle()
    val busy by viewModel.busy.collectAsStateWithLifecycle()
    val error by viewModel.error.collectAsStateWithLifecycle()
    val active = state == MultiplayerEvent.State.Hosting || state == MultiplayerEvent.State.Joined
    val colors = MelonMaterialTheme.colors
    val scheme = if (colors.isLight) lightColorScheme(
        primary = colors.primary, surface = colors.surface, onSurface = colors.onSurface,
    ) else darkColorScheme(primary = colors.secondary, surface = colors.surface, onSurface = colors.onSurface)

    BackHandler { viewModel.close(onClose) }
    MaterialTheme(colorScheme = scheme) {
        Surface(modifier = Modifier.fillMaxSize()) {
            Column(
                modifier = Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(20.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Text(stringResource(R.string.multiplayer), style = MaterialTheme.typography.headlineSmall)
                Text(stringResource(when (state) {
                    MultiplayerEvent.State.Idle -> R.string.multiplayer_idle
                    MultiplayerEvent.State.Discovering -> R.string.multiplayer_discovering
                    MultiplayerEvent.State.Hosting -> R.string.multiplayer_hosting
                    MultiplayerEvent.State.Joined -> R.string.multiplayer_joined
                }))
                if (busy) Text(stringResource(R.string.multiplayer_please_wait))
                error?.let { Text(stringResource(it), color = MaterialTheme.colorScheme.error) }
                if (active) {
                    players.forEach { player ->
                        val status = when (player.status) {
                            1 -> R.string.multiplayer_player_client
                            2 -> R.string.multiplayer_player_host
                            3 -> R.string.multiplayer_player_connecting
                            4 -> R.string.multiplayer_player_disconnected
                            else -> R.string.multiplayer_player_unknown
                        }
                        Text(stringResource(R.string.multiplayer_player_info, player.name, stringResource(status), player.address, player.ping))
                    }
                    Button(onClick = viewModel::leave, enabled = !busy) {
                        Text(stringResource(R.string.multiplayer_leave))
                    }
                } else {
                    OutlinedTextField(
                        value = name, onValueChange = { viewModel.playerName.value = it },
                        label = { Text(stringResource(R.string.multiplayer_player_name)) },
                        singleLine = true, enabled = !busy, modifier = Modifier.fillMaxWidth(),
                    )
                    Text(stringResource(R.string.multiplayer_capacity, count))
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        OutlinedButton(onClick = { viewModel.maxPlayers.value = count - 1 }, enabled = !busy && count > 2) { Text("-") }
                        OutlinedButton(onClick = { viewModel.maxPlayers.value = count + 1 }, enabled = !busy && count < 16) { Text("+") }
                        Button(onClick = viewModel::host, enabled = !busy) { Text(stringResource(R.string.multiplayer_role_host)) }
                    }
                    Button(onClick = viewModel::discover, enabled = !busy) {
                        Text(stringResource(if (state == MultiplayerEvent.State.Discovering) R.string.multiplayer_refresh else R.string.multiplayer_find_games))
                    }
                    if (state == MultiplayerEvent.State.Discovering) {
                        Text(stringResource(R.string.multiplayer_discovered_peers_title))
                        lobbies.forEach { lobby ->
                            OutlinedButton(onClick = { viewModel.join(lobby.host) }, enabled = !busy, modifier = Modifier.fillMaxWidth()) {
                                Text(stringResource(R.string.multiplayer_lobby_info, lobby.sessionName, lobby.players, lobby.maxPlayers,
                                    stringResource(if (lobby.status == 0) R.string.multiplayer_waiting else R.string.multiplayer_playing)))
                            }
                        }
                    }
                    OutlinedTextField(
                        value = host, onValueChange = { viewModel.hostAddress.value = it },
                        label = { Text(stringResource(R.string.multiplayer_host_address)) },
                        singleLine = true, enabled = !busy, modifier = Modifier.fillMaxWidth(),
                    )
                    Text(stringResource(R.string.multiplayer_port_value, stringResource(R.string.multiplayer_fixed_port)))
                    Button(onClick = { viewModel.join(host) }, enabled = !busy) {
                        Text(stringResource(R.string.multiplayer_direct_connect))
                    }
                }
                OutlinedButton(onClick = { viewModel.close(onClose) }, enabled = !busy) {
                    Text(stringResource(R.string.multiplayer_back))
                }
            }
        }
    }
}
