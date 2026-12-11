package dev.ps5tools.remote.ui

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.os.Build
import android.widget.Toast
import dev.ps5tools.remote.R

object DeviceLogin {
    private val hosts = setOf("github.com", "www.google.com", "google.com")
    private val codePattern = Regex("^[A-Z0-9]{4,8}(-[A-Z0-9]{4,8})?$")

    fun allowed(url: String, code: String): Boolean {
        val uri = runCatching { java.net.URI(url) }.getOrNull() ?: return false
        return uri.scheme == "https" && uri.port == -1 && uri.userInfo == null && uri.host in hosts && codePattern.matches(code)
    }
}

fun openDeviceLogin(context: Context, url: String, code: String) {
    if (!DeviceLogin.allowed(url, code)) return
    val clipboard = context.getSystemService(ClipboardManager::class.java)
    clipboard?.setPrimaryClip(ClipData.newPlainText(context.getString(R.string.sign_in_code), code))
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) {
        Toast.makeText(context, R.string.code_copied, Toast.LENGTH_SHORT).show()
    }
    openInBrowser(context, url)
}
