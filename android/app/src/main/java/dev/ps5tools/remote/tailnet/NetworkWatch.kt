package dev.ps5tools.remote.tailnet

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network

class NetworkWatch(context: Context, private val tailnet: TailnetManager) {
    private val cm = context.applicationContext.getSystemService(ConnectivityManager::class.java)
    private var callback: ConnectivityManager.NetworkCallback? = null

    @Synchronized
    fun start() {
        if (callback != null || cm == null) return
        val cb = object : ConnectivityManager.NetworkCallback() {
            private var current: Network? = null
            private var pausedForLoss = false

            override fun onAvailable(network: Network) {
                val previous = current
                current = network
                if (pausedForLoss || (previous != null && previous != network)) {
                    pausedForLoss = false
                    tailnet.resume()
                }
            }

            override fun onLost(network: Network) {
                if (network == current) {
                    current = null
                    pausedForLoss = true
                    tailnet.pause()
                }
            }
        }
        cm.registerDefaultNetworkCallback(cb)
        callback = cb
    }

    @Synchronized
    fun stop() {
        val cb = callback ?: return
        callback = null
        cm?.unregisterNetworkCallback(cb)
    }
}
