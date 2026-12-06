package com.gow3.android.feature.about

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.gow3.android.R
import com.gow3.android.data.ThorQuickStateStore
import com.gow3.android.ui.components.LauncherColors
import java.io.File
import java.text.DateFormat
import java.util.Date
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** Catalog UI only: the current native engine cannot capture or restore states. */
@Composable
internal fun ThorQuickStatesDialog(onDismiss: () -> Unit) {
    val context = LocalContext.current
    var scan by remember { mutableStateOf<ThorQuickStateStore.Scan?>(null) }
    var failed by remember { mutableStateOf(false) }
    var details by remember { mutableStateOf<ThorQuickStateStore.Record?>(null) }
    LaunchedEffect(Unit) {
        val result = withContext(Dispatchers.IO) {
            runCatching { ThorQuickStateStore(File(context.filesDir, "thor-states")).scan() }
        }
        result.onSuccess { scan = it }.onFailure { failed = true }
    }
    Dialog(onDismissRequest = onDismiss, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        Surface(modifier = Modifier.fillMaxSize().padding(16.dp), color = LauncherColors.backgroundBottom,
            shape = MaterialTheme.shapes.large) {
            Column(Modifier.padding(20.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Text(stringResource(R.string.thor_states_title), style = MaterialTheme.typography.headlineSmall,
                        color = LauncherColors.gold, modifier = Modifier.weight(1f))
                    TextButton(onClick = onDismiss) { Text(stringResource(R.string.thor_states_close)) }
                }
                Text(stringResource(R.string.thor_states_unavailable), color = LauncherColors.textPrimary)
                if (failed || (scan?.rejected ?: 0) > 0) Text(stringResource(R.string.thor_states_read_error), color = MaterialTheme.colorScheme.error)
                if (scan == null && !failed) LinearProgressIndicator(Modifier.fillMaxWidth())
                LazyVerticalGrid(columns = GridCells.Adaptive(240.dp), modifier = Modifier.weight(1f),
                    horizontalArrangement = Arrangement.spacedBy(12.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    items(ThorQuickStateStore.Slot.entries) { slot ->
                        val record = scan?.records?.firstOrNull { it.slot == slot }
                        Card(border = BorderStroke(1.dp, LauncherColors.gold.copy(alpha = .45f))) {
                            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                                Text(if (slot == ThorQuickStateStore.Slot.QUICK) stringResource(R.string.thor_states_quick)
                                    else stringResource(R.string.thor_states_manual, slot.ordinal), fontWeight = FontWeight.Bold)
                                Box(Modifier.fillMaxWidth().height(64.dp).background(LauncherColors.backgroundTop).padding(12.dp)) {
                                    Text(stringResource(R.string.thor_states_no_preview), color = LauncherColors.textMuted)
                                }
                                Text(record?.label ?: stringResource(R.string.thor_states_empty))
                                if (record != null) {
                                    Text(DateFormat.getDateTimeInstance().format(Date(record.createdMs)))
                                    Text(stringResource(R.string.thor_states_bytes, record.bytes))
                                    Text(stringResource(R.string.thor_states_unverified), color = LauncherColors.textMuted)
                                }
                                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                    OutlinedButton(onClick = {}, enabled = false, modifier = Modifier.weight(1f)) { Text(stringResource(R.string.thor_states_save)) }
                                    OutlinedButton(onClick = {}, enabled = false, modifier = Modifier.weight(1f)) { Text(stringResource(R.string.thor_states_load)) }
                                }
                                TextButton(onClick = { details = record }, enabled = record != null) { Text(stringResource(R.string.thor_states_details)) }
                            }
                        }
                    }
                }
                Text(stringResource(R.string.thor_states_saves_note), color = LauncherColors.textMuted, style = MaterialTheme.typography.bodySmall)
            }
        }
    }
    details?.let { record ->
        AlertDialog(onDismissRequest = { details = null }, title = { Text(record.label) },
            text = { Text(stringResource(R.string.thor_states_metadata, record.identity.title, record.version,
                record.commit, record.identity.stateAbi, record.sha256)) },
            confirmButton = { TextButton(onClick = { details = null }) { Text(stringResource(R.string.thor_states_close)) } })
    }
}
