package dev.ps5tools.remote.data

import android.content.Context
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import java.net.Inet4Address

fun Context.localLink(): LocalLink? {
    val cm = getSystemService(ConnectivityManager::class.java) ?: return null
    val network = cm.activeNetwork ?: return null
    val caps = cm.getNetworkCapabilities(network) ?: return null
    val local = caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) || caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)
    if (!local) return null
    val props = cm.getLinkProperties(network) ?: return null
    val addr = props.linkAddresses.firstOrNull { it.address is Inet4Address && !it.address.isLoopbackAddress } ?: return null
    return LocalLink(addr.address.hostAddress ?: return null, addr.prefixLength)
}
