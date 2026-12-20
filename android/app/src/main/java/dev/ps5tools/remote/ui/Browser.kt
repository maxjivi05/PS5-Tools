package dev.ps5tools.remote.ui

import android.content.ActivityNotFoundException
import android.content.Context
import android.net.Uri
import androidx.browser.customtabs.CustomTabColorSchemeParams
import androidx.browser.customtabs.CustomTabsIntent
import androidx.core.content.ContextCompat
import dev.ps5tools.remote.R

fun openInBrowser(context: Context, url: String) {
    val uri = Uri.parse(url)
    if (uri.scheme != "https" && uri.scheme != "http") return
    val light = ContextCompat.getColor(context, R.color.brand_surface_light)
    val dark = ContextCompat.getColor(context, R.color.brand_surface_dark)
    val intent = CustomTabsIntent.Builder()
        .setShowTitle(true)
        .setColorScheme(CustomTabsIntent.COLOR_SCHEME_SYSTEM)
        .setColorSchemeParams(
            CustomTabsIntent.COLOR_SCHEME_LIGHT,
            CustomTabColorSchemeParams.Builder().setToolbarColor(light).build(),
        )
        .setColorSchemeParams(
            CustomTabsIntent.COLOR_SCHEME_DARK,
            CustomTabColorSchemeParams.Builder().setToolbarColor(dark).build(),
        )
        .build()
    try {
        intent.launchUrl(context, uri)
    } catch (_: ActivityNotFoundException) {
        return
    }
}
