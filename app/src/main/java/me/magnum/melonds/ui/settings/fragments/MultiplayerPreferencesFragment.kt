package me.magnum.melonds.ui.settings.fragments

import android.os.Bundle
import androidx.preference.EditTextPreference
import dagger.hilt.android.AndroidEntryPoint
import me.magnum.melonds.R
import me.magnum.melonds.domain.repositories.SettingsRepository
import me.magnum.melonds.ui.settings.PreferenceFragmentTitleProvider
import javax.inject.Inject

@AndroidEntryPoint
class MultiplayerPreferencesFragment : BasePreferenceFragment(), PreferenceFragmentTitleProvider {
    @Inject lateinit var settingsRepository: SettingsRepository

    override fun onCreatePreferences(savedInstanceState: Bundle?, rootKey: String?) {
        setPreferencesFromResource(R.xml.pref_multiplayer, rootKey)
        findPreference<EditTextPreference>("lan_player_name")?.apply {
            summaryProvider = androidx.preference.Preference.SummaryProvider<EditTextPreference> {
                settingsRepository.getLanPlayerName()
            }
        }
    }

    override fun getTitle() = getString(R.string.multiplayer)
}
