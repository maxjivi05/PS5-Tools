package dev.ps5tools.remote.data

import android.content.Context
import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.booleanPreferencesKey
import androidx.datastore.preferences.core.MutablePreferences
import androidx.datastore.preferences.core.edit
import androidx.datastore.preferences.core.emptyPreferences
import androidx.datastore.preferences.core.intPreferencesKey
import androidx.datastore.preferences.core.stringPreferencesKey
import androidx.datastore.preferences.preferencesDataStore
import java.io.IOException
import java.util.UUID
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.catch
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.map
import kotlinx.serialization.builtins.ListSerializer
import dev.ps5tools.remote.play.PadConfig

private val Context.settings: DataStore<Preferences> by preferencesDataStore(name = "settings")

class SettingsStore(context: Context) : ConsoleStore {
    private val store = context.applicationContext.settings
    private val data: Flow<Preferences> = store.data.catch { e ->
        if (e is IOException) emit(emptyPreferences()) else throw e
    }

    override val consoles: Flow<List<SavedConsole>> = data.map { ConsoleList.decode(it[CONSOLES]) }.distinctUntilChanged()
    val remoteAccess: Flow<Boolean> = data.map { it[REMOTE] ?: false }.distinctUntilChanged()
    val peerProbes: Flow<List<PeerProbe>> = data.map { decodeProbes(it[PROBES]) }.distinctUntilChanged()
    override val onboarded: Flow<Boolean> = data.map { it[ONBOARDED] == true || ConsoleList.decode(it[CONSOLES]).isNotEmpty() }.distinctUntilChanged()

    val appUpdates: Flow<Boolean> = data.map { it[APP_UPDATES] ?: true }.distinctUntilChanged()

    val noticesOff: Flow<Set<NoticeKind>> = data.map { prefs -> NoticeKind.entries.filterTo(HashSet<NoticeKind>()) { prefs[noticeKey(it)] == false } }.distinctUntilChanged()

    val frameGenTarget: Flow<Int> = data.map { it[FRAME_GEN_TARGET] ?: 0 }.distinctUntilChanged()

    val pad: Flow<PadConfig> = data.map { decodePad(it[PAD]) }.distinctUntilChanged()

    suspend fun savePad(config: PadConfig) {
        write { it[PAD] = appJson.encodeToString(PadConfig.serializer(), config) }
    }

    private fun decodePad(raw: String?): PadConfig = decodeList(raw) { listOf(appJson.decodeFromString(PadConfig.serializer(), it)) }.firstOrNull() ?: PadConfig()

    suspend fun console(id: String): SavedConsole? = consoles.first().firstOrNull { it.id == id }

    override suspend fun setOnboarded() {
        write { it[ONBOARDED] = true }
    }

    suspend fun setRemoteAccess(on: Boolean) {
        write { it[REMOTE] = on }
    }

    suspend fun setAppUpdates(on: Boolean) {
        write { it[APP_UPDATES] = on }
    }

    suspend fun setNotice(kind: NoticeKind, on: Boolean) {
        write { it[noticeKey(kind)] = on }
    }

    suspend fun setFrameGenTarget(target: Int) {
        write { it[FRAME_GEN_TARGET] = target }
    }

    override suspend fun updateConsoles(change: (List<SavedConsole>) -> List<SavedConsole>) {
        write { it[CONSOLES] = ConsoleList.encode(change(ConsoleList.decode(it[CONSOLES]))) }
    }

    suspend fun savePeer(probe: PeerProbe): String {
        var id = ""
        updateConsoles { list ->
            val (next, saved) = Consoles.upsertPeer(list, probe.ip, probe.name, probe.httpPort) { UUID.randomUUID().toString() }
            id = saved
            next
        }
        return id
    }

    suspend fun putProbe(probe: PeerProbe) {
        write { prefs ->
            val list = decodeProbes(prefs[PROBES]).filterNot { it.ip == probe.ip } + probe
            prefs[PROBES] = appJson.encodeToString(ListSerializer(PeerProbe.serializer()), list.takeLast(MAX_PROBES))
            if (probe.isConsole) {
                prefs[CONSOLES] = ConsoleList.encode(Consoles.attachPeers(ConsoleList.decode(prefs[CONSOLES]), list))
            }
        }
    }

    suspend fun clearProbes() {
        write { it.remove(PROBES) }
    }

    private suspend fun write(change: (MutablePreferences) -> Unit) {
        try {
            store.edit { change(it) }
        } catch (_: IOException) {
            return
        }
    }

    private fun decodeProbes(raw: String?): List<PeerProbe> = decodeList(raw) {
        appJson.decodeFromString(ListSerializer(PeerProbe.serializer()), it)
    }

    private companion object {
        val CONSOLES = stringPreferencesKey("consoles")
        val REMOTE = booleanPreferencesKey("remote_access")
        val PROBES = stringPreferencesKey("peer_probes")
        val ONBOARDED = booleanPreferencesKey("onboarded")
        val PAD = stringPreferencesKey("pad_layout")
        val APP_UPDATES = booleanPreferencesKey("app_updates")
        val FRAME_GEN_TARGET = intPreferencesKey("frame_gen_target")
        const val MAX_PROBES = 128

        fun noticeKey(kind: NoticeKind) = booleanPreferencesKey("notify_${kind.key}")
    }
}
