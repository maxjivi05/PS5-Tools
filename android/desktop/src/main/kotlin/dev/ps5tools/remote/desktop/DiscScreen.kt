package dev.ps5tools.remote.desktop

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.Checkbox
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ExposedDropdownMenuBox
import androidx.compose.material3.ExposedDropdownMenuDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.MenuAnchorType
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp
import dev.ps5tools.remote.R
import dev.ps5tools.remote.tailnet.Ipv4
import dev.ps5tools.remote.ui.PressButton
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch

private const val DEFAULT_FIRMWARE = "13.20"

private enum class DiscPage { NETWORK, RUN, DONE }

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun DiscScreen(tool: DiscTool, firstIp: String?, onBack: () -> Unit) {
    val texts = DiscTexts.current
    val scope = rememberCoroutineScope()
    var page by remember { mutableStateOf(DiscPage.NETWORK) }
    var ip by remember { mutableStateOf(firstIp.orEmpty()) }
    var network by remember { mutableStateOf<DiscNetwork?>(null) }
    var firmware by remember { mutableStateOf(DEFAULT_FIRMWARE) }
    var confirmed by remember { mutableStateOf(false) }
    var checking by remember { mutableStateOf(false) }
    var step by remember { mutableStateOf<DiscStep?>(null) }
    var error by remember { mutableStateOf<String?>(null) }
    var job by remember { mutableStateOf<Job?>(null) }
    val running = job != null

    val check: () -> Unit = {
        scope.launch {
            checking = true
            error = null
            network = null
            confirmed = false
            try {
                val found = tool.network(ip.trim())
                if (found.unsupported) {
                    error = texts.text("discfix.error.firmware", "fw" to found.firmware)
                } else if (found.rights == DiscNetwork.MISSING) {
                    error = texts.text("discfix.error.rights")
                } else {
                    firmware = found.firmware.ifEmpty { DEFAULT_FIRMWARE }
                    network = found
                }
            } catch (failure: DiscFailure) {
                error = texts.text(failure.key)
            } finally {
                checking = false
            }
        }
    }
    val run: (DiscNetwork) -> Unit = { target ->
        error = null
        step = DiscStep(0, "discfix.progress.starting")
        job = scope.launch {
            try {
                tool.fix(target, firmware) { step = it }
                page = DiscPage.DONE
            } catch (failure: DiscFailure) {
                error = texts.text(failure.key)
            } finally {
                step = null
                job = null
            }
        }
    }
    LaunchedEffect(tool) { if (firstIp != null) check() }

    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text(texts.text("discfix.title")) },
                navigationIcon = {
                    IconButton(onClick = onBack, enabled = !running) {
                        Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = stringResource(R.string.back))
                    }
                },
            )
        },
    ) { padding ->
        Column(
            Modifier.fillMaxSize().padding(padding).verticalScroll(rememberScrollState()).padding(horizontal = 24.dp, vertical = 8.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp),
        ) {
            when (page) {
                DiscPage.NETWORK -> {
                    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        OutlinedTextField(
                            value = ip,
                            onValueChange = {
                                ip = it
                                network = null
                            },
                            label = { Text(texts.text("discfix.ps5_ip")) },
                            placeholder = { Text(stringResource(R.string.ip_placeholder)) },
                            singleLine = true,
                            enabled = !checking,
                            modifier = Modifier.weight(1f),
                        )
                        PressButton(onClick = check, enabled = !checking && Ipv4.isLiteral(ip.trim())) { Text(texts.text("discfix.check")) }
                    }
                    if (checking) LinearProgressIndicator(Modifier.fillMaxWidth())
                    network?.let { found ->
                        NetworkValues(found, firmware, onFirmware = { firmware = it })
                        if (found.rights == DiscNetwork.ASK) Text(texts.text("discfix.rights_note"), style = MaterialTheme.typography.bodyMedium)
                        Row(
                            Modifier.fillMaxWidth().toggleable(value = confirmed, role = Role.Checkbox, onValueChange = { confirmed = it }),
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.spacedBy(12.dp),
                        ) {
                            Checkbox(checked = confirmed, onCheckedChange = null)
                            Text(texts.text("discfix.manual_done"), style = MaterialTheme.typography.bodyMedium)
                        }
                        PressButton(onClick = { page = DiscPage.RUN }, enabled = confirmed) { Text(texts.text("discfix.continue")) }
                    }
                }
                DiscPage.RUN -> {
                    listOf("discfix.run_s1", "discfix.run_s2", "discfix.run_s3").forEachIndexed { index, key ->
                        Text("${index + 1}. ${texts.text(key)}", style = MaterialTheme.typography.bodyLarge)
                    }
                    step?.let { now ->
                        LinearProgressIndicator(progress = { now.percent / 100f }, modifier = Modifier.fillMaxWidth())
                        Text(texts.text(now.key.takeIf(texts::has) ?: "discfix.progress.starting"), style = MaterialTheme.typography.titleSmall, color = MaterialTheme.colorScheme.primary)
                    }
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        if (running) {
                            TextButton(onClick = { job?.cancel() }) { Text(stringResource(R.string.cancel)) }
                        } else {
                            TextButton(onClick = {
                                error = null
                                page = DiscPage.NETWORK
                            }) { Text(texts.text("discfix.back")) }
                            PressButton(onClick = { network?.let(run) }) { Text(texts.text("discfix.start")) }
                        }
                    }
                }
                DiscPage.DONE -> {
                    Text(texts.text("discfix.done_title"), style = MaterialTheme.typography.titleLarge)
                    Text(texts.text("discfix.done_body"), style = MaterialTheme.typography.bodyLarge)
                    Text(texts.text("discfix.done_note"), style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        TextButton(onClick = { page = DiscPage.RUN }) { Text(texts.text("discfix.again")) }
                        PressButton(onClick = onBack) { Text(stringResource(R.string.close)) }
                    }
                }
            }
            error?.let { Text(it, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.error) }
        }
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun NetworkValues(network: DiscNetwork, firmware: String, onFirmware: (String) -> Unit) {
    val texts = DiscTexts.current
    var open by remember { mutableStateOf(false) }
    ExposedDropdownMenuBox(expanded = open, onExpandedChange = { open = it }) {
        OutlinedTextField(
            value = firmware,
            onValueChange = {},
            readOnly = true,
            singleLine = true,
            label = { Text(texts.text("discfix.firmware")) },
            trailingIcon = { ExposedDropdownMenuDefaults.TrailingIcon(expanded = open) },
            modifier = Modifier.menuAnchor(MenuAnchorType.PrimaryNotEditable).fillMaxWidth(),
        )
        ExposedDropdownMenu(expanded = open, onDismissRequest = { open = false }) {
            network.firmwares.forEach { version ->
                DropdownMenuItem(text = { Text(version) }, onClick = {
                    onFirmware(version)
                    open = false
                })
            }
        }
    }
    Text(texts.text("discfix.manual_intro"), style = MaterialTheme.typography.bodyMedium)
    Text(texts.text("discfix.manual_path"), style = MaterialTheme.typography.bodyMedium)
    Surface(shape = MaterialTheme.shapes.large, color = MaterialTheme.colorScheme.surfaceContainerHigh) {
        SelectionContainer {
            Column(Modifier.fillMaxWidth().padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                listOf(
                    "discfix.ip" to network.recommended.ip,
                    "discfix.subnet" to network.recommended.mask,
                    "discfix.gateway" to network.recommended.gateway,
                    "discfix.dns" to texts.text("discfix.dns_keep"),
                ).forEach { (label, value) ->
                    Row {
                        Text(texts.text(label), style = MaterialTheme.typography.bodyMedium)
                        Spacer(Modifier.weight(1f))
                        Text(value, style = MaterialTheme.typography.titleSmall)
                    }
                }
            }
        }
    }
}
