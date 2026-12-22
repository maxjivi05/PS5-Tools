package dev.ps5tools.remote.play

import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext

class PlaySlot {
    private class Holder(val owner: Any, val shut: suspend () -> Unit)

    private val lock = Mutex()
    private var holder: Holder? = null

    suspend fun take(owner: Any, shut: suspend () -> Unit, block: suspend () -> Unit) = lock.withLock {
        if (holder?.owner !== owner) {
            empty()
            holder = Holder(owner, shut)
        }
        block()
    }

    suspend fun hold(owner: Any, block: suspend () -> Unit) = lock.withLock {
        if (holder?.owner === owner) block()
    }

    suspend fun leave(owner: Any) = lock.withLock {
        if (holder?.owner === owner) empty()
    }

    private suspend fun empty() = withContext(NonCancellable) {
        val last = holder
        holder = null
        last?.shut?.invoke()
    }
}
