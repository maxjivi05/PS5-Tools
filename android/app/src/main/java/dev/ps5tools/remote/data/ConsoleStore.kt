package dev.ps5tools.remote.data

import java.util.UUID
import kotlinx.coroutines.flow.Flow
import kotlinx.serialization.SerializationException
import kotlinx.serialization.builtins.ListSerializer

interface ConsoleStore {
    val consoles: Flow<List<SavedConsole>>
    val onboarded: Flow<Boolean>

    suspend fun setOnboarded()

    suspend fun updateConsoles(change: (List<SavedConsole>) -> List<SavedConsole>)

    suspend fun savePairing(id: String, keys: RpKeys, ip: String) {
        updateConsoles { list -> list.map { if (it.id == id) it.copy(rp = keys, lanIp = ip) else it } }
    }

    suspend fun saveLan(ip: String, info: DiscoverInfo): String {
        var id = ""
        updateConsoles { list ->
            val (next, saved) = Consoles.upsertLan(list, ip, info) { UUID.randomUUID().toString() }
            id = saved
            next
        }
        return id
    }

    suspend fun remove(id: String) = updateConsoles { list -> list.filterNot { it.id == id } }
}

object ConsoleList {
    private val serializer = ListSerializer(SavedConsole.serializer())

    fun encode(list: List<SavedConsole>): String = appJson.encodeToString(serializer, list)

    fun decode(raw: String?): List<SavedConsole> = decodeList(raw) { appJson.decodeFromString(serializer, it) }
}

fun <T> decodeList(raw: String?, parse: (String) -> List<T>): List<T> {
    if (raw.isNullOrEmpty()) return emptyList()
    return try {
        parse(raw)
    } catch (_: SerializationException) {
        emptyList()
    } catch (_: IllegalArgumentException) {
        emptyList()
    }
}
