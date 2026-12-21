package com.armsx2.ui.network

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.FilterChip
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.unit.dp
import com.armsx2.data.library.LibraryRefresh
import com.armsx2.i18n.str
import com.armsx2.net.GameShareDiscovery
import com.armsx2.net.GameShareServer
import com.armsx2.net.NearbyShare
import com.armsx2.net.NetDocumentsProvider
import com.armsx2.net.NetFailure
import com.armsx2.net.NetProbe
import com.armsx2.net.NetProbeResult
import com.armsx2.net.NetShare
import com.armsx2.net.NetShares
import com.armsx2.net.NetStatus
import com.armsx2.runtime.MainActivityRuntime
import com.armsx2.ui.common.ArmsBackdrop
import com.armsx2.ui.common.ArmsTopBar
import com.armsx2.ui.common.GlassPanel
import com.armsx2.ui.common.PadModal
import com.armsx2.ui.common.RoundAction
import com.armsx2.ui.settings.HelpText
import com.armsx2.ui.settings.ToggleRow
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.util.UUID

/**
 * Manage the game folders that live on the LAN. A share added here can be put into the library with
 * one tap; from then on it behaves like any other game folder, except the disc images are read over
 * the network as the game asks for them (nothing is copied to the device).
 */
@Composable
fun NetworkSharesScreen(onBack: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var shares by remember { mutableStateOf(NetShares.load(context)) }
    var editing by remember { mutableStateOf<NetShare?>(null) }
    var dialogOpen by remember { mutableStateOf(false) }
    var statuses by remember { mutableStateOf<Map<String, ShareStatus>>(emptyMap()) }
    val folders = MainActivityRuntime.romsDirs.value
    // This device offering its own folders, and the devices found that offer theirs.
    var sharing by remember { mutableStateOf(GameShareServer.isEnabled(context)) }
    var finding by remember { mutableStateOf(false) }
    var nearby by remember { mutableStateOf<List<NearbyShare>?>(null) }
    val askLocalNetwork = com.armsx2.remoteplay.rememberLocalNetworkAccess()

    fun setSharing(enabled: Boolean) {
        if (!enabled) {
            GameShareServer.setEnabled(context, false)
            sharing = false
            return
        }
        // Reading and writing the Wi-Fi needs Android 17's local network grant; ask for it here
        // rather than switch sharing on and let the server fail to open a socket.
        askLocalNetwork { granted ->
            if (granted) {
                GameShareServer.setEnabled(context, true)
                sharing = GameShareServer.isRunning()
            }
        }
    }

    fun findNearby() {
        finding = true
        nearby = null
        scope.launch {
            val found = withContext(Dispatchers.IO) { GameShareDiscovery.browse() }
            finding = false
            nearby = found
        }
    }

    /**
     * Lists the share's root on a background thread and remembers the outcome. A share is only put
     * into the library (or taken out of it) once it has answered, so a typo in the address or the
     * password is reported here instead of becoming an empty folder in the game list.
     */
    fun probe(share: NetShare, onSuccess: (() -> Unit)? = null) {
        statuses = statuses + (share.id to ShareStatus.Testing)
        scope.launch {
            val result = withContext(Dispatchers.IO) { NetProbe.test(share) }
            statuses = statuses + (share.id to ShareStatus.Done(result))
            if (result is NetProbeResult.Ok)
                onSuccess?.invoke()
        }
    }

    /**
     * A device found nearby becomes an ordinary network folder in one tap: saved, tested, and put
     * into the library only if its folders answer.
     */
    fun addNearby(device: NearbyShare) {
        val share = device.toShare()
        if (!NetShares.add(context, share))
            return
        shares = NetShares.load(context)
        probe(share) {
            val tree = NetDocumentsProvider.treeUri(share.id).toString()
            if (tree !in MainActivityRuntime.romsDirs.value) {
                MainActivityRuntime.setRomsDirs(MainActivityRuntime.romsDirs.value + tree)
                LibraryRefresh.request()
            }
            nearby = nearby?.filterNot { it.host == device.host && it.port == device.port }
        }
    }

    ArmsBackdrop {
        Column(Modifier.fillMaxSize().padding(horizontal = 16.dp)) {
            ArmsTopBar(
                title = str("lan.title"),
                subtitle = str("lan.subtitle"),
                leading = { RoundAction("←", str("lan.back"), onBack) },
                actions = {
                    RoundAction("＋", str("lan.add"), {
                        editing = null
                        dialogOpen = true
                    })
                },
            )
            LazyColumn(
                modifier = Modifier.fillMaxSize(),
                contentPadding = PaddingValues(top = 12.dp, bottom = 28.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                item {
                    GlassPanel(Modifier.fillMaxWidth()) {
                        Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                            Text(str("lan.share.title"), style = MaterialTheme.typography.titleMedium)
                            HelpText(str("lan.share.help"))
                            ToggleRow(str("lan.share.enable"), sharing, field = "lanShareEnabled") { setSharing(it) }
                            if (sharing)
                                Text(
                                    str("lan.share.folders").format(GameShareServer.folderNames(context).size)
                                        + " · " + str("lan.share.port") + " " + GameShareServer.port(context),
                                    style = MaterialTheme.typography.bodySmall,
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                )
                            TextButton(onClick = { findNearby() }, enabled = !finding) {
                                Text(str(if (finding) "lan.finding" else "lan.find"))
                            }
                            HelpText(str("lan.findHelp"))
                            val results = nearby
                            when {
                                results == null -> {}
                                results.isEmpty() -> Text(
                                    str("lan.findNone"),
                                    style = MaterialTheme.typography.bodySmall,
                                    color = MaterialTheme.colorScheme.error,
                                )
                                else -> {
                                    Text(str("lan.found"), style = MaterialTheme.typography.bodySmall)
                                    results.forEach { device ->
                                        Row(
                                            verticalAlignment = Alignment.CenterVertically,
                                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                                        ) {
                                            Text(
                                                "${device.name} · ${device.host}",
                                                style = MaterialTheme.typography.bodyMedium,
                                                modifier = Modifier.weight(1f, fill = true),
                                            )
                                            TextButton(onClick = { addNearby(device) }) {
                                                Text(str("lan.libraryAdd"))
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                if (shares.isEmpty())
                    item { Text(str("lan.empty"), style = MaterialTheme.typography.bodyMedium) }
                items(shares, key = { it.id }) { share ->
                    val tree = NetDocumentsProvider.treeUri(share.id).toString()
                    val inLibrary = tree in folders
                    // A failure the library recorded while scanning this share is shown until the
                    // next test: that is the only way a query's error can ever reach the user.
                    val status = statuses[share.id]
                        ?: NetStatus.failureOf(share.id)?.let { ShareStatus.Done(NetProbeResult.Failed(it, null)) }
                    GlassPanel(Modifier.fillMaxWidth()) {
                        Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                            Text(share.name, style = MaterialTheme.typography.titleMedium)
                            Text(
                                share.address,
                                style = MaterialTheme.typography.bodySmall,
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                            StatusLine(status)
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(4.dp),
                            ) {
                                TextButton(
                                    onClick = { probe(share) },
                                    enabled = status !is ShareStatus.Testing,
                                ) { Text(str("lan.test")) }
                                TextButton(onClick = {
                                    probe(share) {
                                        val current = MainActivityRuntime.romsDirs.value
                                        MainActivityRuntime.setRomsDirs(
                                            if (inLibrary) current - tree else current + tree,
                                        )
                                        LibraryRefresh.request()
                                    }
                                }) {
                                    Text(str(if (inLibrary) "lan.libraryRemove" else "lan.libraryAdd"))
                                }
                                TextButton(onClick = {
                                    editing = share
                                    dialogOpen = true
                                }) { Text(str("lan.edit")) }
                                TextButton(onClick = {
                                    if (!NetShares.remove(context, share.id))
                                        return@TextButton
                                    NetDocumentsProvider.dropClient(share.id)
                                    NetStatus.clear(share.id)
                                    MainActivityRuntime.setRomsDirs(
                                        MainActivityRuntime.romsDirs.value - tree,
                                    )
                                    LibraryRefresh.request()
                                    statuses = statuses - share.id
                                    shares = NetShares.load(context)
                                }) { Text(str("lan.remove")) }
                            }
                        }
                    }
                }
            }
        }
    }

    if (dialogOpen) {
        ShareDialog(
            initial = editing,
            onDismiss = { dialogOpen = false },
            onSave = { share ->
                // A save that could not seal the password leaves the dialog open with the error
                // instead of closing as if it had worked.
                val saved = NetShares.add(context, share)
                if (saved) {
                    NetDocumentsProvider.dropClient(share.id)
                    NetStatus.clear(share.id)
                    statuses = statuses - share.id
                    shares = NetShares.load(context)
                    dialogOpen = false
                }
                saved
            },
        )
    }
}

/** The outcome of the last connection test for one share, as the card shows it. */
private sealed interface ShareStatus {
    data object Testing : ShareStatus
    data class Done(val result: NetProbeResult) : ShareStatus
}

@Composable
private fun StatusLine(status: ShareStatus?) {
    when (status) {
        null -> {}
        ShareStatus.Testing -> Text(
            str("lan.testing"),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        is ShareStatus.Done -> {
            val result = status.result
            val text = when (result) {
                is NetProbeResult.Ok ->
                    if (result.entries == 0) str("lan.testEmpty") else str("lan.testOk").format(result.entries)
                is NetProbeResult.Failed ->
                    str("lan.testFailed").format(str(failureKey(result.failure)))
            }
            Text(
                text,
                style = MaterialTheme.typography.bodySmall,
                color = when (result) {
                    is NetProbeResult.Ok -> MaterialTheme.colorScheme.primary
                    is NetProbeResult.Failed -> MaterialTheme.colorScheme.error
                },
            )
        }
    }
}

private fun failureKey(failure: NetFailure): String = when (failure) {
    NetFailure.AUTH -> "lan.errAuth"
    NetFailure.DENIED -> "lan.errDenied"
    NetFailure.NOT_FOUND -> "lan.errNotFound"
    NetFailure.UNREACHABLE -> "lan.errUnreachable"
    NetFailure.RANGE -> "lan.errRange"
    NetFailure.UNKNOWN -> "lan.errUnknown"
}

@Composable
private fun ShareDialog(initial: NetShare?, onDismiss: () -> Unit, onSave: (NetShare) -> Boolean) {
    var kind by remember { mutableStateOf(initial?.kind ?: NetShare.Kind.SMB) }
    var name by remember { mutableStateOf(initial?.name.orEmpty()) }
    var host by remember { mutableStateOf(initial?.host.orEmpty()) }
    var port by remember { mutableStateOf(initial?.port?.takeIf { it > 0 }?.toString().orEmpty()) }
    var path by remember { mutableStateOf(initial?.path.orEmpty()) }
    var user by remember { mutableStateOf(initial?.user.orEmpty()) }
    var password by remember { mutableStateOf(initial?.password.orEmpty()) }
    var passwordVisible by remember { mutableStateOf(false) }
    var saveFailed by remember { mutableStateOf(false) }
    var https by remember { mutableStateOf(initial?.https ?: false) }

    // PadModal, never a Compose Dialog: a window-based modal eats the gamepad's keys before
    // MainActivity.dispatchKeyEvent, which is where this app's whole D-pad navigation lives.
    val scroll = rememberScrollState()
    PadModal(key = "lan-share", onDismiss = onDismiss, scrollState = scroll) {
        GlassPanel(Modifier.fillMaxWidth(0.92f)) {
            Column(
                modifier = Modifier.verticalScroll(scroll),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                Text(
                    str(if (initial == null) "lan.add" else "lan.edit"),
                    style = MaterialTheme.typography.titleLarge,
                )
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    NetShare.Kind.entries.forEach { option ->
                        FilterChip(
                            selected = kind == option,
                            onClick = { kind = option },
                            label = { Text(option.name) },
                        )
                    }
                }
                OutlinedTextField(
                    value = name,
                    onValueChange = { name = it },
                    label = { Text(str("lan.name")) },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth(),
                )
                OutlinedTextField(
                    value = host,
                    onValueChange = { host = it },
                    label = { Text(str("lan.host")) },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth(),
                )
                OutlinedTextField(
                    value = port,
                    onValueChange = { port = it.filter(Char::isDigit) },
                    label = { Text(str("lan.port")) },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth(),
                )
                OutlinedTextField(
                    value = path,
                    onValueChange = { path = it },
                    label = { Text(str(if (kind == NetShare.Kind.SMB) "lan.pathSmb" else "lan.pathDav")) },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth(),
                )
                OutlinedTextField(
                    value = user,
                    onValueChange = { user = it },
                    label = { Text(str("lan.user")) },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth(),
                )
                OutlinedTextField(
                    value = password,
                    onValueChange = {
                        password = it
                        saveFailed = false
                    },
                    label = { Text(str("lan.password")) },
                    singleLine = true,
                    visualTransformation = if (passwordVisible)
                        VisualTransformation.None
                    else
                        PasswordVisualTransformation(),
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Password),
                    trailingIcon = {
                        TextButton(onClick = { passwordVisible = !passwordVisible }) {
                            Text(str(if (passwordVisible) "lan.passwordHide" else "lan.passwordShow"))
                        }
                    },
                    modifier = Modifier.fillMaxWidth(),
                )
                if (kind == NetShare.Kind.WEBDAV) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        Switch(checked = https, onCheckedChange = { https = it })
                        Text(str("lan.https"))
                    }
                }
                if (saveFailed)
                    Text(
                        str("lan.saveFailed"),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.error,
                    )
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.End) {
                    TextButton(onClick = onDismiss) { Text(str("lan.cancel")) }
                    TextButton(
                        enabled = host.isNotBlank(),
                        onClick = {
                            saveFailed = !onSave(
                                NetShare(
                                    id = initial?.id ?: UUID.randomUUID().toString(),
                                    kind = kind,
                                    name = name.ifBlank { host.trim() },
                                    host = host.trim(),
                                    port = port.toIntOrNull() ?: 0,
                                    path = path.trim(),
                                    user = user.trim(),
                                    password = password,
                                    https = https,
                                ),
                            )
                        },
                    ) { Text(str("lan.save")) }
                }
            }
        }
    }
}
