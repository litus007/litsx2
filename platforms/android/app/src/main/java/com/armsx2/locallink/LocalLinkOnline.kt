package com.armsx2.locallink

import android.util.Log
import androidx.compose.runtime.mutableStateOf
import androidx.core.content.edit
import com.armsx2.BuildConfig
import com.armsx2.runtime.MainActivityRuntime

/**
 * Cicle de vida del pont de joc local per internet ([SupabaseRelayBridge]).
 *
 * La configuració es desa a les preferències quan s'apliquen els ajustos de xarxa ([configure]) i
 * es llegeix en iniciar la sessió ([start]), perquè la VM pot arrencar en un procés que encara no
 * ha tornat a carregar els ajustos. El pont viu exactament mentre dura la partida: s'obre just
 * abans de `runVMThread` (així ja escolta quan l'adaptador envia el primer HELLO) i es tanca quan
 * la VM acaba.
 */
object LocalLinkOnline {
    private const val TAG = "LocalLinkOnline"
    private const val KEY_ENABLED = "ll.online.enabled"
    private const val KEY_HOST = "ll.online.host"
    private const val KEY_PORT = "ll.online.port"
    private const val KEY_ROOM = "ll.online.room"

    /** Estat observable per a la interfície (Xarxa > Joc local). */
    val state = mutableStateOf(SupabaseRelayBridge.State.STOPPED)

    /** Hi ha dades de Supabase a la compilació? Si no, la funció es mostra desactivada. */
    val available: Boolean get() = BuildConfig.SUPABASE_URL.isNotBlank() && BuildConfig.SUPABASE_KEY.isNotBlank()

    @Volatile private var bridge: SupabaseRelayBridge? = null

    fun configure(enabled: Boolean, host: Boolean, port: Int, room: String) {
        MainActivityRuntime.prefs.edit {
            putBoolean(KEY_ENABLED, enabled)
            putBoolean(KEY_HOST, host)
            putInt(KEY_PORT, port)
            putString(KEY_ROOM, room)
        }
    }

    @Synchronized
    fun start() {
        stop()
        if (!available) return
        val p = MainActivityRuntime.prefs
        if (!p.getBoolean(KEY_ENABLED, false)) return
        val room = p.getString(KEY_ROOM, "").orEmpty()
        if (room.length !in 4..12) return
        val b = SupabaseRelayBridge(
            projectUrl = BuildConfig.SUPABASE_URL,
            apiKey = BuildConfig.SUPABASE_KEY,
            room = room,
            isHost = p.getBoolean(KEY_HOST, false),
            port = p.getInt(KEY_PORT, 19072).coerceIn(1024, 65535),
            onState = { state.value = it },
            log = { Log.i(TAG, it) },
        )
        bridge = b
        runCatching { b.start() }.onFailure {
            Log.w(TAG, "no s'ha pogut iniciar el pont: $it")
            bridge = null
            state.value = SupabaseRelayBridge.State.STOPPED
        }
    }

    @Synchronized
    fun stop() {
        bridge?.let { runCatching { it.stop() } }
        bridge = null
        state.value = SupabaseRelayBridge.State.STOPPED
    }
}
