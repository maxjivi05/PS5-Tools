package dev.ps5tools.remote.ui

import android.content.ActivityNotFoundException
import android.content.Context
import android.net.Uri
import android.provider.DocumentsContract
import android.webkit.CookieManager
import android.webkit.URLUtil
import android.webkit.ValueCallback
import android.webkit.WebChromeClient
import android.widget.Toast
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.ActivityResultLauncher
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalContext
import dev.ps5tools.remote.R
import dev.ps5tools.remote.app
import dev.ps5tools.remote.data.Http
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

class WebPicker {
    internal var one: ActivityResultLauncher<Array<String>>? = null
    internal var many: ActivityResultLauncher<Array<String>>? = null
    private var waiting: ValueCallback<Array<Uri>>? = null

    fun show(callback: ValueCallback<Array<Uri>>, params: WebChromeClient.FileChooserParams) {
        cancel()
        waiting = callback
        val launcher = if (params.mode == WebChromeClient.FileChooserParams.MODE_OPEN) one else many
        try {
            launcher?.launch(WebFiles.types(params.acceptTypes)) ?: cancel()
        } catch (_: ActivityNotFoundException) {
            cancel()
        }
    }

    fun cancel() = answer(emptyList())

    internal fun answer(files: List<Uri>) {
        val callback = waiting ?: return
        waiting = null
        callback.onReceiveValue(if (files.isEmpty()) null else files.toTypedArray())
    }
}

object WebFiles {
    private const val ANY = "*/*"
    private val NAME = Regex("""filename="([^"]+)"""")

    fun types(accept: Array<String>?): Array<String> {
        val wanted = accept.orEmpty().filter { it.isNotBlank() }
        return if (wanted.isEmpty() || wanted.any { '/' !in it }) arrayOf(ANY) else wanted.toTypedArray()
    }

    fun name(disposition: String?): String? = disposition?.let { NAME.find(it) }?.groupValues?.get(1)
}

@Composable
fun rememberWebPicker(): WebPicker {
    val picker = remember { WebPicker() }
    picker.one = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { picker.answer(listOfNotNull(it)) }
    picker.many = rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { picker.answer(it) }
    return picker
}

@Composable
fun rememberWebSaver(): (String, String?, String?) -> Unit {
    val context = LocalContext.current
    var source by rememberSaveable { mutableStateOf<String?>(null) }
    var agent by rememberSaveable { mutableStateOf<String?>(null) }
    val launcher = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("application/octet-stream")) { target ->
        val url = source
        source = null
        if (target != null && url != null) save(context.applicationContext, url, agent, target)
    }
    return { url, userAgent, disposition ->
        source = url
        agent = userAgent
        try {
            launcher.launch(WebFiles.name(disposition) ?: URLUtil.guessFileName(url, disposition, null))
        } catch (_: ActivityNotFoundException) {
            source = null
        }
    }
}

private fun save(context: Context, url: String, agent: String?, target: Uri) {
    context.app().scope.launch {
        val headers = listOfNotNull(
            CookieManager.getInstance().getCookie(url)?.let { "Cookie" to it },
            agent?.let { "User-Agent" to it },
        ).toMap()
        val saved = Http.save(url, SAVE_TIMEOUT_MS, headers) { runCatching { context.contentResolver.openOutputStream(target, "wt") }.getOrNull() }
        if (!saved) withContext(Dispatchers.IO) { runCatching { DocumentsContract.deleteDocument(context.contentResolver, target) } }
        withContext(Dispatchers.Main) {
            Toast.makeText(context, if (saved) R.string.orbit_done else R.string.orbit_failed, Toast.LENGTH_SHORT).show()
        }
    }
}

private const val SAVE_TIMEOUT_MS = 60_000
