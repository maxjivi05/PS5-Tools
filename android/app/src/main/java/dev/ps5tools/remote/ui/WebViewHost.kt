package dev.ps5tools.remote.ui

import android.annotation.SuppressLint
import android.graphics.Bitmap
import android.net.Uri
import android.view.View
import android.view.ViewGroup
import android.webkit.JavascriptInterface
import android.webkit.RenderProcessGoneDetail
import android.webkit.ValueCallback
import android.webkit.WebChromeClient
import android.webkit.WebResourceError
import android.webkit.WebResourceRequest
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.platform.LocalContext
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.compose.ui.viewinterop.AndroidView
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import kotlinx.coroutines.delay
import org.json.JSONObject

@SuppressLint("SetJavaScriptEnabled")
@Composable
fun WebViewHost(
    url: String,
    onLoadFailed: () -> Unit,
    modifier: Modifier = Modifier,
    reload: Int = 0,
    visible: Boolean = true,
    onPainted: (Boolean) -> Unit = {},
    onLink: (String?, Int) -> Boolean = { _, _ -> false },
    storageKey: String? = null,
    onStorage: (String?) -> Unit = {},
    phoneSignIn: Boolean = false,
    active: Boolean = true,
    onExit: (() -> Unit)? = null,
    onRemotePlay: (() -> Unit)? = null,
    onGone: () -> Unit = {},
) {
    val context = LocalContext.current
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    val failed by rememberUpdatedState(onLoadFailed)
    val isActive by rememberUpdatedState(active)
    var canGoBack by remember { mutableStateOf(false) }
    var progress by remember { mutableIntStateOf(0) }
    var painted by remember { mutableStateOf(false) }
    var broken by remember { mutableStateOf(false) }
    val link by rememberUpdatedState(onLink)
    val gone by rememberUpdatedState(onGone)
    val picker = rememberWebPicker()
    val saveFile by rememberUpdatedState(rememberWebSaver())
    val shareFile by rememberUpdatedState(rememberWebSharer())
    val background = MaterialTheme.colorScheme.surface.toArgb()
    val signInRef = remember { arrayOfNulls<() -> Unit>(1) }
    val loaded = remember { arrayOfNulls<String>(1) }
    val deviceRef = remember { arrayOfNulls<(String, String) -> Unit>(1) }
    val playRef = remember { arrayOfNulls<() -> Unit>(1) }
    val webView = remember {
        WebView(context).apply {
            layoutParams = ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
            setBackgroundColor(background)
            settings.javaScriptEnabled = true
            settings.domStorageEnabled = true
            settings.allowFileAccess = false
            settings.allowContentAccess = false
            settings.mixedContentMode = WebSettings.MIXED_CONTENT_NEVER_ALLOW
            settings.setSupportMultipleWindows(false)
            settings.javaScriptCanOpenWindowsAutomatically = false
            val view = this
            addJavascriptInterface(
                object {
                    @JavascriptInterface
                    fun googleReady(): Boolean = PhoneSignIn.available

                    @JavascriptInterface
                    fun googleSignIn() {
                        view.post { if (onHome(view, loaded[0])) signInRef[0]?.invoke() }
                    }

                    @JavascriptInterface
                    fun hasRemotePlay(): Boolean = playRef[0] != null

                    @JavascriptInterface
                    fun remotePlay() {
                        view.post { if (onHome(view, loaded[0])) playRef[0]?.invoke() }
                    }

                    @JavascriptInterface
                    fun openDeviceLogin(url: String, code: String) {
                        view.post { if (onHome(view, loaded[0])) deviceRef[0]?.invoke(url, code) }
                    }

                    @JavascriptInterface
                    fun shareFile(path: String) {
                        view.post { if (onHome(view, loaded[0])) share(view, path, shareFile) }
                    }
                },
                "PS5ToolsApp",
            )
            setDownloadListener { url, userAgent, disposition, _, _ ->
                if (sameOrigin(Uri.parse(url), loaded[0]?.let(Uri::parse))) saveFile(url, userAgent, disposition) else openInBrowser(context, url)
            }
        }
    }
    val startSignIn = rememberPhoneSignIn { result ->
        val (code, error) = when (result) {
            is PhoneSignInResult.Code -> result.code to ""
            PhoneSignInResult.Cancelled -> "" to "cancelled"
            PhoneSignInResult.Failed -> "" to "failed"
        }
        webView.evaluateJavascript("window.__ps5tGoogle&&window.__ps5tGoogle(${JSONObject.quote(code)},${JSONObject.quote(error)})", null)
    }
    signInRef[0] = if (phoneSignIn && PhoneSignIn.available) startSignIn else null
    playRef[0] = onRemotePlay
    deviceRef[0] = if (phoneSignIn) { url, code -> openDeviceLogin(context, url, code) } else null
    val clearOnFinish = remember { booleanArrayOf(false) }
    val loadedNonce = remember { intArrayOf(reload) }
    val painter by rememberUpdatedState(onPainted)
    LaunchedEffect(painted, broken) { painter(painted && !broken) }
    LaunchedEffect(background) { webView.setBackgroundColor(background) }
    val dark = isSystemInDarkTheme()
    val shownDark = remember { booleanArrayOf(dark) }
    LaunchedEffect(dark) {
        if (shownDark[0] != dark) {
            shownDark[0] = dark
            if (loaded[0] != null && !broken) webView.reload()
        }
    }

    webView.webViewClient = remember {
        object : WebViewClient() {
            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean {
                val target = request.url
                val home = loaded[0]?.let(Uri::parse)
                if (sameOrigin(target, home)) return false
                if (link(target.host, if (target.port == -1) ConsoleState.DEFAULT_PORT else target.port)) return true
                openInBrowser(view.context, target.toString())
                return true
            }

            override fun onPageStarted(view: WebView, url: String?, favicon: Bitmap?) {
                canGoBack = view.canGoBack()
            }

            override fun onPageFinished(view: WebView, url: String?) {
                if (clearOnFinish[0]) {
                    clearOnFinish[0] = false
                    view.clearHistory()
                }
                canGoBack = view.canGoBack()
                painted = true
            }

            override fun doUpdateVisitedHistory(view: WebView, url: String?, isReload: Boolean) {
                canGoBack = view.canGoBack()
            }

            override fun onReceivedError(view: WebView, request: WebResourceRequest, error: WebResourceError) {
                if (request.isForMainFrame) {
                    broken = true
                    view.stopLoading()
                    failed()
                }
            }

            override fun onRenderProcessGone(view: WebView, detail: RenderProcessGoneDetail): Boolean {
                gone()
                return true
            }
        }
    }

    webView.webChromeClient = remember {
        object : WebChromeClient() {
            override fun onProgressChanged(view: WebView, newProgress: Int) {
                progress = newProgress
            }

            override fun onShowFileChooser(view: WebView, callback: ValueCallback<Array<Uri>>, params: FileChooserParams): Boolean {
                picker.show(callback, params)
                return true
            }
        }
    }

    val storage by rememberUpdatedState(onStorage)
    if (storageKey != null) {
        LaunchedEffect(storageKey, url) {
            val script = "(function(){try{return localStorage.getItem(${JSONObject.quote(storageKey)})}catch(e){return null}})()"
            val home = Uri.parse(url)
            while (true) {
                val current = webView.url?.let(Uri::parse)
                if (current != null && current.host == home.host && current.port == home.port) {
                    webView.evaluateJavascript(script) { storage(it) }
                }
                delay(STORAGE_POLL_MS)
            }
        }
    }

    val exit by rememberUpdatedState(onExit)
    BackHandler(enabled = active && (canGoBack || exit != null)) {
        webView.evaluateJavascript("(function(){try{return !!(window.__ps5tBack&&window.__ps5tBack())}catch(e){return false}})()") { handled ->
            if (handled == "true") return@evaluateJavascript
            if (webView.canGoBack()) webView.goBack() else exit?.invoke()
        }
    }

    DisposableEffect(lifecycle) {
        val observer = LifecycleEventObserver { _, event ->
            when (event) {
                Lifecycle.Event.ON_RESUME -> if (isActive) webView.onResume()
                Lifecycle.Event.ON_PAUSE -> webView.onPause()
                else -> {}
            }
        }
        lifecycle.addObserver(observer)
        onDispose {
            lifecycle.removeObserver(observer)
            picker.cancel()
            webView.stopLoading()
            webView.destroy()
        }
    }

    LaunchedEffect(active) {
        if (!active) webView.onPause() else if (lifecycle.currentState.isAtLeast(Lifecycle.State.RESUMED)) webView.onResume()
    }

    val reveal = animateFloatAsState(if (painted && !broken) 1f else 0f, tween(Motion.PAGE_MS, easing = Motion.Ease), label = "reveal")
    Box(modifier) {
        AndroidView(
            factory = { webView },
            modifier = Modifier.fillMaxSize().graphicsLayer { alpha = reveal.value },
            update = { view ->
                view.visibility = if (visible) View.VISIBLE else View.INVISIBLE
                if (loaded[0] != url || loadedNonce[0] != reload) {
                    val retry = loaded[0] == url
                    clearOnFinish[0] = loaded[0] != null
                    loaded[0] = url
                    loadedNonce[0] = reload
                    progress = 0
                    if (retry || broken) painted = false
                    broken = false
                    view.loadUrl(url)
                }
            },
        )
        AnimatedVisibility(
            visible = painted && !broken && progress in 0 until 100,
            enter = fadeIn(),
            exit = fadeOut(),
            modifier = Modifier.align(Alignment.TopCenter),
        ) {
            val shown by animateFloatAsState(progress / 100f, label = "load")
            LinearProgressIndicator(progress = { shown }, modifier = Modifier.fillMaxWidth())
        }
    }
}

private const val STORAGE_POLL_MS = 2_000L

private fun share(view: WebView, path: String, shareFile: (String, String?, (Boolean) -> Unit) -> Unit) {
    val home = Uri.parse(view.url)
    val answer = { ok: Boolean -> if (onHome(view, home.toString())) view.evaluateJavascript("window.__ps5tShared&&window.__ps5tShared($ok)", null) }
    if (WebFiles.shareable(path)) shareFile("${home.scheme}://${home.encodedAuthority}$path", view.settings.userAgentString, answer) else answer(false)
}

private fun onHome(view: WebView, home: String?): Boolean = sameOrigin(view.url?.let(Uri::parse), home?.let(Uri::parse))

private fun sameOrigin(a: Uri?, b: Uri?): Boolean = a != null && b != null && a.host == b.host && a.port == b.port
