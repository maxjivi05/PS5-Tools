package dev.ps5tools.remote.ui

import android.content.ActivityNotFoundException
import android.content.ClipData
import android.content.Context
import android.content.Intent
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
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalContext
import androidx.core.content.FileProvider
import dev.ps5tools.remote.R
import dev.ps5tools.remote.app
import dev.ps5tools.remote.data.Http
import java.io.File
import java.util.concurrent.atomic.AtomicBoolean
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
    private const val SHARE_PATH = "/api/debug/export"
    private const val SHARE_NAME = "ps5-tools-logs"
    private const val ZIP = ".zip"
    private const val MAX_NAME = 80
    private val NAME = Regex("""filename="([^"]+)"""")
    private val UNSAFE = Regex("[^A-Za-z0-9._-]+")

    fun types(accept: Array<String>?): Array<String> {
        val wanted = accept.orEmpty().filter { it.isNotBlank() }
        return if (wanted.isEmpty() || wanted.any { '/' !in it }) arrayOf(ANY) else wanted.toTypedArray()
    }

    fun name(disposition: String?): String? = disposition?.let { NAME.find(it) }?.groupValues?.get(1)

    fun shareable(path: String): Boolean = path.startsWith(SHARE_PATH) && ".." !in path && path.none { it <= ' ' || it == '\\' }

    fun shareName(disposition: String?): String {
        val stem = name(disposition).orEmpty().removeSuffix(ZIP).replace(UNSAFE, "_").trim('.', '_').take(MAX_NAME)
        return stem.ifEmpty { SHARE_NAME } + ZIP
    }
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

@Composable
fun rememberWebSharer(): (String, String?, (Boolean) -> Unit) -> Unit {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val busy = remember { AtomicBoolean() }
    return share@{ url, agent, onDone ->
        if (!busy.compareAndSet(false, true)) return@share
        scope.launch {
            try {
                val file = fetchShared(context, url, agent)
                onDone(file != null && openShareSheet(context, file))
            } finally {
                busy.set(false)
            }
        }
    }
}

private suspend fun fetchShared(context: Context, url: String, agent: String?): File? = withContext(Dispatchers.IO) {
    val folder = File(context.cacheDir, SHARED_DIR)
    folder.mkdirs()
    folder.listFiles()?.filter { it.isFile }?.forEach { it.delete() }
    var file: File? = null
    val saved = Http.save(url, SAVE_TIMEOUT_MS, webHeaders(url, agent)) { disposition ->
        File(folder, WebFiles.shareName(disposition)).also { file = it }.outputStream()
    }
    if (!saved) file?.delete()
    file.takeIf { saved }
}

private fun openShareSheet(context: Context, file: File): Boolean = try {
    val uri = FileProvider.getUriForFile(context, "${context.packageName}.updates", file)
    val send = Intent(Intent.ACTION_SEND)
        .setType("application/zip")
        .putExtra(Intent.EXTRA_STREAM, uri)
        .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
    send.clipData = ClipData.newRawUri(file.name, uri)
    context.startActivity(Intent.createChooser(send, null))
    true
} catch (_: ActivityNotFoundException) {
    false
} catch (_: IllegalArgumentException) {
    false
}

private fun webHeaders(url: String, agent: String?): Map<String, String> = listOfNotNull(
    CookieManager.getInstance().getCookie(url)?.let { "Cookie" to it },
    agent?.let { "User-Agent" to it },
).toMap()

private fun save(context: Context, url: String, agent: String?, target: Uri) {
    context.app().scope.launch {
        val saved = Http.save(url, SAVE_TIMEOUT_MS, webHeaders(url, agent)) { runCatching { context.contentResolver.openOutputStream(target, "wt") }.getOrNull() }
        if (!saved) withContext(Dispatchers.IO) { runCatching { DocumentsContract.deleteDocument(context.contentResolver, target) } }
        withContext(Dispatchers.Main) {
            Toast.makeText(context, if (saved) R.string.orbit_done else R.string.orbit_failed, Toast.LENGTH_SHORT).show()
        }
    }
}

private const val SAVE_TIMEOUT_MS = 60_000
private const val SHARED_DIR = "shared"
