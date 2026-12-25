package dev.ps5tools.remote.desktop

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Close
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import dev.ps5tools.remote.R
import dev.ps5tools.remote.ui.PressButton
import java.nio.file.Path
import java.util.Locale
import javax.swing.JFileChooser
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun GamesScreen(links: GameLinks, onOpen: (String) -> Unit, onBack: () -> Unit) {
    val roots by links.roots.collectAsState()
    val consoles by links.consoles.collectAsState()
    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text(stringResource(R.string.game_folders)) },
                navigationIcon = { IconButton(onClick = onBack) { Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = stringResource(R.string.back)) } },
            )
        },
    ) { padding ->
        Column(
            Modifier.fillMaxSize().padding(padding).verticalScroll(rememberScrollState()).padding(horizontal = 24.dp, vertical = 8.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp),
        ) {
            if (roots.isEmpty()) Text(stringResource(R.string.game_folders_intro), style = MaterialTheme.typography.bodyLarge)
            val finished = consoles.sumOf { it.link.finished.collectAsState().value }
            roots.forEach { FolderRow(it, finished) { links.remove(it) } }
            PressButton(onClick = { chooseFolder()?.let(links::add) }) { Text(stringResource(R.string.game_folders_add)) }
            consoles.forEach { ConsoleCard(it, onOpen) }
        }
    }
}

@Composable
private fun FolderRow(root: Path, finished: Int, onRemove: () -> Unit) {
    val info by produceState<Pair<ListedFolder?, Int>?>(null, root, finished) {
        value = withContext(Dispatchers.IO) { GameFolders(listOf(root)).let { it.folders().firstOrNull() to it.games().size } }
    }
    Surface(shape = MaterialTheme.shapes.large, color = MaterialTheme.colorScheme.surfaceContainerHigh) {
        Row(Modifier.fillMaxWidth().padding(start = 16.dp, end = 4.dp, top = 8.dp, bottom = 8.dp), verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f)) {
                Text(root.toString(), style = MaterialTheme.typography.titleSmall, maxLines = 1, overflow = TextOverflow.Ellipsis)
                info?.let { (folder, games) ->
                    val text = if (folder == null) stringResource(R.string.game_folders_missing) else stringResource(R.string.game_folders_info, games, size(folder.free))
                    Text(text, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                }
            }
            IconButton(onClick = onRemove) { Icon(Icons.Default.Close, contentDescription = stringResource(R.string.game_folders_remove)) }
        }
    }
}

@Composable
private fun ConsoleCard(item: LinkedConsole, onOpen: (String) -> Unit) {
    val state by item.link.state.collectAsState()
    val transfer by item.link.transfer.collectAsState()
    Surface(shape = MaterialTheme.shapes.large, color = MaterialTheme.colorScheme.surfaceContainerHigh) {
        Column(Modifier.fillMaxWidth().padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Column(Modifier.weight(1f)) {
                    Text(item.console.name, style = MaterialTheme.typography.titleMedium)
                    Text(stringResource(label(state)), style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                }
                if (state == LinkState.READY) TextButton(onClick = { onOpen(item.console.id) }) { Text(stringResource(R.string.game_folders_open)) }
            }
            if (state == LinkState.SIGN_IN) SignInFields(item.link)
            transfer?.let { TransferView(it) }
        }
    }
}

@Composable
private fun TransferView(transfer: GameTransfer) {
    val title = if (transfer.checking) R.string.game_move_checking else if (transfer.toConsole) R.string.game_move_to_console else R.string.game_move_to_pc
    val part = if (transfer.total > 0) (transfer.done.toFloat() / transfer.total).coerceIn(0f, 1f) else 0f
    Text(stringResource(title, transfer.name), style = MaterialTheme.typography.bodyMedium)
    LinearProgressIndicator(progress = { part }, modifier = Modifier.fillMaxWidth())
    Row(horizontalArrangement = Arrangement.SpaceBetween, modifier = Modifier.fillMaxWidth()) {
        Text("${(part * 100).toInt()}%", style = MaterialTheme.typography.labelLarge)
        Text(stringResource(R.string.game_move_size, size(transfer.done), size(transfer.total)), style = MaterialTheme.typography.bodySmall)
        Text(if (transfer.rate > 0) stringResource(R.string.game_move_speed, size(transfer.rate)) else "", style = MaterialTheme.typography.bodySmall)
    }
}

@Composable
private fun SignInFields(link: GameLink) {
    val scope = rememberCoroutineScope()
    var user by remember { mutableStateOf("") }
    var password by remember { mutableStateOf("") }
    var refused by remember { mutableStateOf(false) }
    OutlinedTextField(value = user, onValueChange = { user = it }, label = { Text(stringResource(R.string.game_folders_user)) }, singleLine = true, modifier = Modifier.fillMaxWidth())
    OutlinedTextField(
        value = password,
        onValueChange = { password = it },
        label = { Text(stringResource(R.string.game_folders_password)) },
        singleLine = true,
        isError = refused,
        visualTransformation = PasswordVisualTransformation(),
        modifier = Modifier.fillMaxWidth(),
    )
    PressButton(onClick = { scope.launch { refused = !link.signIn(user, password) } }, enabled = user.isNotBlank() && password.isNotEmpty()) {
        Text(stringResource(R.string.game_folders_sign_in))
    }
}

private fun label(state: LinkState): Int = when (state) {
    LinkState.OFFLINE -> R.string.game_folders_offline
    LinkState.SIGN_IN -> R.string.game_folders_locked
    LinkState.OUTDATED -> R.string.game_folders_outdated
    LinkState.READY -> R.string.game_folders_ready
}

private fun size(bytes: Long): String {
    val units = listOf("KB", "MB", "GB", "TB")
    var value = bytes / 1024.0
    var unit = 0
    while (value >= 1024 && unit < units.lastIndex) {
        value /= 1024
        unit++
    }
    return String.format(Locale.getDefault(), "%.1f %s", value, units[unit])
}

private fun chooseFolder(): Path? {
    val chooser = JFileChooser().apply { fileSelectionMode = JFileChooser.DIRECTORIES_ONLY }
    return if (chooser.showOpenDialog(null) == JFileChooser.APPROVE_OPTION) chooser.selectedFile.toPath() else null
}
