package dev.ps5tools.remote.ui

import androidx.annotation.StringRes
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.selection.toggleable
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBar
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp
import dev.ps5tools.remote.BuildConfig
import dev.ps5tools.remote.R

data class Credit(@StringRes val name: Int, @StringRes val author: Int?, @StringRes val licence: Int)

data class CreditLine(val name: String, val detail: String)

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun AboutScreen(credits: List<Credit>, onBack: () -> Unit, checkUpdates: Boolean? = null, onCheckUpdates: (Boolean) -> Unit = {}, onLossless: (() -> Unit)? = null) {
    val lines = credits.map { credit ->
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
            if (onLossless != null) {
                item {
                    ListItem(
                        headlineContent = { Text(stringResource(R.string.lossless_title)) },
                        modifier = Modifier.clickable(role = Role.Button, onClick = onLossless),
                    )
                }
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
