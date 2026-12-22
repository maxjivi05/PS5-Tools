package dev.ps5tools.remote.ui

import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.ConsoleLosslessError
import dev.ps5tools.remote.data.LosslessProblem
import dev.ps5tools.remote.data.LosslessState

val LosslessProblem.label: Int
    get() = when (this) {
        LosslessProblem.NOT_LOSSLESS -> R.string.lossless_not
        LosslessProblem.FAILED -> R.string.lossless_failed
    }

private val ConsoleLosslessError.label: Int
    get() = when (this) {
        ConsoleLosslessError.SIGN_IN -> R.string.lossless_sign_in
        ConsoleLosslessError.NOT_LOSSLESS -> R.string.lossless_not
        ConsoleLosslessError.NO_SPACE -> R.string.install_error_space
        ConsoleLosslessError.FAILED -> R.string.lossless_failed
        ConsoleLosslessError.OFFLINE -> R.string.error_offline
    }

@Composable
fun rememberLosslessPicker(onPick: (Uri) -> Unit): () -> Unit {
    val launcher = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { if (it != null) onPick(it) }
    return { launcher.launch(arrayOf("*/*")) }
}

@Composable
fun LosslessProgress(progress: Float) = LinearProgressIndicator(progress = { progress }, modifier = Modifier.fillMaxWidth())

@Composable
private fun modelsText(lsfg3: Boolean, lsfg4: Boolean): String = stringResource(
    when {
        lsfg3 && lsfg4 -> R.string.lossless_models
        lsfg4 -> R.string.lossless_lsfg4
        else -> R.string.lossless_old
    },
)

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun LosslessScreen(vm: LosslessViewModel, onBack: () -> Unit, onOpen: (String) -> Unit) {
    val file by vm.file.collectAsStateWithLifecycle()
    val consoles by vm.consoles.collectAsStateWithLifecycle()
    var sendTo by rememberSaveable { mutableStateOf<String?>(null) }
    val pick = rememberLosslessPicker { vm.import(it) }
    val pickAndSend = rememberLosslessPicker { uri -> sendTo?.let { vm.importAndSend(it, uri) } }
    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text(stringResource(R.string.lossless_title)) },
                navigationIcon = {
                    IconButton(onClick = onBack) {
                        Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = stringResource(R.string.back))
                    }
                },
            )
        },
    ) { padding ->
        LazyColumn(Modifier.fillMaxSize().padding(padding), contentPadding = PaddingValues(bottom = 24.dp)) {
            item(key = "file") { FileRow(file, onPick = pick, onCancel = vm::cancelImport, onRemove = vm::remove) }
            if (consoles.isNotEmpty()) {
                item(key = "consoles") { SectionHeader(stringResource(R.string.consoles)) }
                items(consoles, key = { it.id }) { console ->
                    ConsoleRow(
                        console,
                        onSend = {
                            if (vm.canSend()) {
                                vm.send(console.id)
                            } else {
                                sendTo = console.id
                                pickAndSend()
                            }
                        },
                        onCancel = vm::cancelSend,
                        onRemove = { vm.removeFrom(console.id) },
                        onOpen = { onOpen(console.id) },
                    )
                }
            }
        }
    }
}

@Composable
private fun FileRow(file: LosslessState, onPick: () -> Unit, onCancel: () -> Unit, onRemove: () -> Unit) {
    val models = file.models ?: return
    val problem = file.problem
    StatusRow(
        title = if (models.any) modelsText(models.lsfg3, models.lsfg4) else stringResource(R.string.lossless_names),
        status = when {
            file.progress != null -> stringResource(R.string.lossless_preparing)
            problem != null -> stringResource(problem.label)
            models.any -> stringResource(R.string.lossless_ready)
            else -> null
        },
        failed = problem != null,
        progress = file.progress,
        onCancel = onCancel,
    ) {
        FilledTonalButton(onClick = onPick) { Text(stringResource(if (models.any) R.string.lossless_replace else R.string.lossless_import)) }
        if (models.any) TextButton(onClick = onRemove) { Text(stringResource(R.string.remove)) }
    }
}

@Composable
private fun ConsoleRow(console: ConsoleLosslessUi, onSend: () -> Unit, onCancel: () -> Unit, onRemove: () -> Unit, onOpen: () -> Unit) {
    StatusRow(
        title = console.name,
        status = when {
            console.progress != null -> stringResource(R.string.install_step_sending)
            console.error != null -> stringResource(console.error.label)
            console.state.ready -> stringResource(R.string.lossless_ready)
            console.state.imported -> stringResource(R.string.lossless_imported)
            else -> null
        },
        failed = console.error != null,
        progress = console.progress,
        onCancel = onCancel,
    ) {
        if (console.error == ConsoleLosslessError.SIGN_IN) {
            FilledTonalButton(onClick = onOpen) { Text(stringResource(R.string.lan_open)) }
            return@StatusRow
        }
        FilledTonalButton(onClick = onSend, enabled = !console.busy) {
            Text(stringResource(if (console.state.imported) R.string.lossless_replace else R.string.lossless_send))
        }
        if (console.state.imported) TextButton(onClick = onRemove, enabled = !console.busy) { Text(stringResource(R.string.remove)) }
    }
}

@Composable
private fun StatusRow(title: String, status: String?, failed: Boolean, progress: Float?, onCancel: () -> Unit, actions: @Composable () -> Unit) {
    ListItem(
        headlineContent = { Text(title) },
        supportingContent = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                if (status != null) Text(status, color = if (failed) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurfaceVariant)
                if (progress != null) LosslessProgress(progress)
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    if (progress != null) TextButton(onClick = onCancel) { Text(stringResource(R.string.cancel)) } else actions()
                }
            }
        },
    )
}
