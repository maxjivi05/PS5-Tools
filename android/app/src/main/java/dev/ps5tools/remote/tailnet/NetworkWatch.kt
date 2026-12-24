package dev.ps5tools.remote.tailnet

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.asSharedFlow

class NetworkWatch(context: Context, private val tailnet: TailnetManager) {
    private val cm = context.applicationContext.getSystemService(ConnectivityManager::class.java)
    private var callback: ConnectivityManager.NetworkCallback? = null
    private val _changes = MutableSharedFlow<Unit>(extraBufferCapacity = 1, onBufferOverflow = BufferOverflow.DROP_OLDEST)
    val changes: SharedFlow<Unit> = _changes.asSharedFlow()

    @Synchronized
    fun start() {
        if (callback != null || cm == null) return
        val cb = object : ConnectivityManager.NetworkCallback() {
            private var current: Network? = null
            private var pausedForLoss = cm.activeNetwork == null

            override fun onAvailable(network: Network) {
                val previous = current
                current = network
                if (pausedForLoss || (previous != null && previous != network)) {
                    pausedForLoss = false
                    tailnet.resume()
                    _changes.tryEmit(Unit)
                }
            }

            override fun onLost(network: Network) {
                if (network == current) {
                    current = null
                    pausedForLoss = true
                    tailnet.pause()
                    _changes.tryEmit(Unit)
                }
            }
        }
        cm.registerDefaultNetworkCallback(cb)
        callback = cb
    }
}
