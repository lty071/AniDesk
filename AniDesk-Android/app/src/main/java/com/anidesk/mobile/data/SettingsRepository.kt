package com.anidesk.mobile.data

import android.content.Context
import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.edit
import androidx.datastore.preferences.core.stringPreferencesKey
import androidx.datastore.preferences.preferencesDataStore
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.map

private val Context.settingsDataStore: DataStore<Preferences> by preferencesDataStore(name = "anidesk_settings")

data class ServerConfig(
    val serverUrl: String = "",
    val token: String = "",
) {
    val normalizedUrl: String
        get() = serverUrl.trim().trimEnd('/')

    val configured: Boolean
        get() = normalizedUrl.isNotEmpty() && token.isNotBlank()
}

class SettingsRepository(private val context: Context) {
    private val store = context.applicationContext.settingsDataStore

    val config: Flow<ServerConfig> = store.data.map { prefs ->
        ServerConfig(
            serverUrl = prefs[KEY_SERVER_URL] ?: "",
            token = prefs[KEY_TOKEN] ?: "",
        )
    }

    suspend fun save(serverUrl: String, token: String) {
        store.edit { prefs ->
            prefs[KEY_SERVER_URL] = serverUrl.trim().trimEnd('/')
            prefs[KEY_TOKEN] = token.trim()
        }
    }

    private companion object {
        val KEY_SERVER_URL = stringPreferencesKey("server_url")
        val KEY_TOKEN = stringPreferencesKey("token")
    }
}