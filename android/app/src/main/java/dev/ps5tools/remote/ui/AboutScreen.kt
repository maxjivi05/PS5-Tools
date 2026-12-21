package dev.ps5tools.remote.ui

import androidx.annotation.StringRes
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Switch
import androidx.compose.foundation.selection.toggleable
import androidx.compose.ui.semantics.Role
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBar
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import dev.ps5tools.remote.BuildConfig
import dev.ps5tools.remote.R

data class Credit(@StringRes val name: Int, @StringRes val author: Int?, @StringRes val licence: Int)

object Credits {
    val all: List<Credit> = listOf(
        Credit(R.string.credit_androidx_activity, R.string.author_android, R.string.lic_apache),
        Credit(R.string.credit_androidx_browser, R.string.author_android, R.string.lic_apache),
        Credit(R.string.credit_androidx_compose, R.string.author_android, R.string.lic_apache),
        Credit(R.string.credit_androidx_core, R.string.author_android, R.string.lic_apache),
        Credit(R.string.credit_androidx_datastore, R.string.author_android, R.string.lic_apache),
        Credit(R.string.credit_androidx_lifecycle, R.string.author_android, R.string.lic_apache),
        Credit(R.string.credit_androidx_navigation, R.string.author_android, R.string.lic_apache),
        Credit(R.string.credit_bearssl, R.string.author_bearssl, R.string.lic_mit),
        Credit(R.string.credit_chiaki, R.string.author_chiaki, R.string.lic_agpl3),
        Credit(R.string.credit_armsx3, R.string.author_armsx3, R.string.lic_gpl2_later),
        Credit(R.string.credit_dxvk, R.string.author_dxvk, R.string.lic_zlib),
        Credit(R.string.credit_eden, R.string.author_eden, R.string.lic_gpl3_later),
        Credit(R.string.credit_lsfg_vk, R.string.author_lsfg_vk, R.string.lic_gpl3),
        Credit(R.string.credit_droiddeck, R.string.author_droiddeck, R.string.lic_gpl3),
        Credit(R.string.credit_elfldr, R.string.author_ps5_payload_dev, R.string.lic_gpl3),
        Credit(R.string.credit_play_auth, R.string.author_google, R.string.lic_android_sdk),
        Credit(R.string.credit_kotlin, R.string.author_jetbrains, R.string.lic_apache),
        Credit(R.string.credit_coroutines, R.string.author_jetbrains, R.string.lic_apache),
        Credit(R.string.credit_serialization, R.string.author_jetbrains, R.string.lic_apache),
        Credit(R.string.credit_lwip, R.string.author_lwip, R.string.lic_bsd3),
        Credit(R.string.credit_material_icons, R.string.author_google, R.string.lic_apache),
        Credit(R.string.credit_mbedtls, R.string.author_mbedtls, R.string.lic_apache),
        Credit(R.string.credit_monocypher, R.string.author_monocypher, R.string.lic_monocypher),
        Credit(R.string.credit_playactor, R.string.author_playactor, R.string.lic_isc),
        Credit(R.string.credit_pldmgr, R.string.author_itsplk, R.string.lic_gpl3),
        Credit(R.string.credit_ps5upload_rp, R.string.author_ps5upload, R.string.lic_gpl3),
        Credit(R.string.credit_ps5upload, R.string.author_ps5upload, R.string.lic_gpl3),
        Credit(R.string.credit_tailscale, R.string.author_tailscale, R.string.lic_bsd3),
        Credit(R.string.credit_wireguard, R.string.author_wireguard, R.string.lic_mit),
    )
}

data class CreditLine(val name: String, val detail: String)

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun AboutScreen(onBack: () -> Unit, checkUpdates: Boolean?, onCheckUpdates: (Boolean) -> Unit, onLossless: () -> Unit) {
    val lines = Credits.all.map { credit ->
        val licence = stringResource(credit.licence)
        CreditLine(
            name = stringResource(credit.name),
            detail = credit.author?.let { stringResource(R.string.credit_line, stringResource(it), licence) } ?: licence,
        )
    }.sortedBy { it.name.lowercase() }
    val bar = TopAppBarDefaults.pinnedScrollBehavior()
    Scaffold(
        modifier = Modifier.nestedScroll(bar.nestedScrollConnection),
        topBar = {
            TopAppBar(
                title = { Text(stringResource(R.string.about)) },
                scrollBehavior = bar,
                navigationIcon = {
                    IconButton(onClick = onBack) {
                        Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = stringResource(R.string.back))
                    }
                },
            )
        },
    ) { padding ->
        LazyColumn(Modifier.fillMaxSize().padding(padding), contentPadding = PaddingValues(bottom = 24.dp)) {
            item {
                ListItem(
                    headlineContent = { Text(stringResource(R.string.app_name)) },
                    supportingContent = { Text(stringResource(R.string.version, BuildConfig.VERSION_NAME)) },
                )
            }
            if (checkUpdates != null) {
                item(key = "updates") {
                    ListItem(
                        headlineContent = { Text(stringResource(R.string.app_update_check)) },
                        trailingContent = { Switch(checked = checkUpdates, onCheckedChange = null) },
                        modifier = Modifier.animateItem().toggleable(value = checkUpdates, role = Role.Switch, onValueChange = onCheckUpdates),
                    )
                }
            }
            item {
                ListItem(
                    headlineContent = { Text(stringResource(R.string.lossless_title)) },
                    modifier = Modifier.clickable(role = Role.Button, onClick = onLossless),
                )
            }
            item {
                ListItem(
                    headlineContent = { Text(stringResource(R.string.license)) },
                    supportingContent = { Text(stringResource(R.string.app_licence_id)) },
                )
            }
            item {
                SectionHeader(stringResource(R.string.credits))
            }
            items(lines, key = { it.name }) { line ->
                ListItem(
                    headlineContent = { Text(line.name) },
                    supportingContent = { Text(line.detail) },
                )
            }
        }
    }
}
