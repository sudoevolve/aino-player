package com.aino.player.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.CloudSync
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Visibility
import androidx.compose.material.icons.filled.VisibilityOff
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilterChip
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.aino.player.BuildConfig
import com.aino.player.core.AppPrefs
import com.aino.player.core.SourcesSnapshot
import com.aino.player.core.WebdavConfig
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

@Composable
fun SettingsScreen(
    prefs: AppPrefs,
    sources: SourcesSnapshot,
    sourcesBusy: Boolean,
    webdav: WebdavConfig,
    webdavBusy: Boolean,
    webdavProgress: String,
    onUpdatePrefs: ((AppPrefs) -> AppPrefs) -> Unit,
    onImportSourceUrl: (String, Boolean) -> Unit,
    onUpdateSubscription: (String) -> Unit,
    onUpdateAllSubscriptions: () -> Unit,
    onRemoveSubscription: (String) -> Unit,
    onSetSubAutoUpdate: (Boolean) -> Unit,
    onRemoveSource: (String) -> Unit,
    onUpdateWebdav: ((WebdavConfig) -> WebdavConfig) -> Unit,
    onWebdavTest: () -> Unit,
    onWebdavUpload: () -> Unit,
    onWebdavDownload: () -> Unit,
    onWebdavSync: () -> Unit
) {
    var sourceUrl by remember { mutableStateOf("") }
    var showWebdavPassword by remember { mutableStateOf(false) }

    LazyColumn(
        modifier = Modifier.fillMaxSize(),
        contentPadding = PaddingValues(16.dp),
        verticalArrangement = Arrangement.spacedBy(16.dp)
    ) {
        item {
            Text(
                text = "音源、同步与设置",
                style = MaterialTheme.typography.headlineSmall,
                fontWeight = FontWeight.Bold
            )
        }

        // ---- 1. WebDAV 云同步 ----
        item {
            Card(
                shape = RoundedCornerShape(16.dp),
                colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surface)
            ) {
                Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Icon(Icons.Default.CloudSync, contentDescription = null, tint = MaterialTheme.colorScheme.primary)
                        Spacer(Modifier.width(8.dp))
                        Text("WebDAV 云同步", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.Bold)
                    }
                    Text(
                        "与桌面端 Aino Player 互通，同步设置、歌单、收藏与在线音源订阅。",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant
                    )

                    OutlinedTextField(
                        value = webdav.url,
                        onValueChange = { v -> onUpdateWebdav { it.copy(url = v) } },
                        label = { Text("服务器地址") },
                        placeholder = { Text("https://dav.jianguoyun.com/dav/") },
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth()
                    )
                    OutlinedTextField(
                        value = webdav.username,
                        onValueChange = { v -> onUpdateWebdav { it.copy(username = v) } },
                        label = { Text("用户名（可选）") },
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth()
                    )
                    OutlinedTextField(
                        value = webdav.password,
                        onValueChange = { v -> onUpdateWebdav { it.copy(password = v) } },
                        label = { Text("密码 / 应用密码") },
                        singleLine = true,
                        visualTransformation = if (showWebdavPassword) VisualTransformation.None else PasswordVisualTransformation(),
                        trailingIcon = {
                            IconButton(onClick = { showWebdavPassword = !showWebdavPassword }) {
                                Icon(
                                    imageVector = if (showWebdavPassword) Icons.Default.VisibilityOff else Icons.Default.Visibility,
                                    contentDescription = "显示/隐藏密码"
                                )
                            }
                        },
                        modifier = Modifier.fillMaxWidth()
                    )
                    OutlinedTextField(
                        value = webdav.remoteDir,
                        onValueChange = { v -> onUpdateWebdav { it.copy(remoteDir = v) } },
                        label = { Text("远端目录") },
                        placeholder = { Text("aino-player") },
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth()
                    )

                    SettingSwitchRow(
                        title = "启动时自动同步",
                        subtitle = "打开 App 后自动与云端双向合并",
                        checked = webdav.autoSyncOnStart,
                        onCheckedChange = { on -> onUpdateWebdav { it.copy(autoSyncOnStart = on) } }
                    )
                    SettingSwitchRow(
                        title = "同步账号登录 Cookie",
                        subtitle = "包含网易云 / QQ 登录态（仅建议私人可信服务开启）",
                        checked = webdav.syncCookies,
                        onCheckedChange = { on -> onUpdateWebdav { it.copy(syncCookies = on) } }
                    )

                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(8.dp)
                    ) {
                        Button(
                            onClick = onWebdavSync,
                            enabled = !webdavBusy,
                            modifier = Modifier.weight(1f)
                        ) {
                            if (webdavBusy) {
                                CircularProgressIndicator(modifier = Modifier.size(16.dp), strokeWidth = 2.dp)
                                Spacer(Modifier.width(6.dp))
                            }
                            Text(if (webdavBusy) "同步中…" else "立即同步")
                        }
                        OutlinedButton(
                            onClick = onWebdavTest,
                            enabled = !webdavBusy
                        ) {
                            Text("测试连接")
                        }
                    }

                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(8.dp)
                    ) {
                        OutlinedButton(
                            onClick = onWebdavUpload,
                            enabled = !webdavBusy,
                            modifier = Modifier.weight(1f)
                        ) {
                            Text("上传到云端")
                        }
                        OutlinedButton(
                            onClick = onWebdavDownload,
                            enabled = !webdavBusy,
                            modifier = Modifier.weight(1f)
                        ) {
                            Text("从云端拉取")
                        }
                    }

                    val statusLine = when {
                        webdavProgress.isNotBlank() -> webdavProgress
                        webdav.lastStatus.isNotBlank() -> {
                            if (webdav.lastSyncAt > 0L) {
                                val fmt = SimpleDateFormat("yyyy-MM-dd HH:mm", Locale.getDefault())
                                "上次同步 ${fmt.format(Date(webdav.lastSyncAt * 1000L))} · ${webdav.lastStatus}"
                            } else webdav.lastStatus
                        }
                        else -> ""
                    }
                    if (statusLine.isNotBlank()) {
                        Text(
                            text = statusLine,
                            style = MaterialTheme.typography.bodySmall,
                            color = when {
                                webdavProgress.isNotBlank() -> MaterialTheme.colorScheme.primary
                                webdav.lastOk -> MaterialTheme.colorScheme.onSurfaceVariant
                                else -> MaterialTheme.colorScheme.error
                            }
                        )
                    }
                }
            }
        }

        // ---- 2. 在线音源与订阅 ----
        item {
            Card(
                shape = RoundedCornerShape(16.dp),
                colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surface)
            ) {
                Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text("在线音源与订阅", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.Bold)
                        TextButton(onClick = onUpdateAllSubscriptions, enabled = !sourcesBusy && sources.subscriptions.isNotEmpty()) {
                            Icon(Icons.Default.Refresh, contentDescription = null, modifier = Modifier.size(16.dp))
                            Spacer(Modifier.width(4.dp))
                            Text("更新全部")
                        }
                    }

                    OutlinedTextField(
                        value = sourceUrl,
                        onValueChange = { sourceUrl = it },
                        label = { Text("音源源码直链") },
                        placeholder = { Text("https://m-api.ceseet.me/script") },
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth()
                    )

                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(8.dp)
                    ) {
                        Button(
                            onClick = {
                                val target = sourceUrl.trim()
                                if (target.isNotEmpty()) {
                                    onImportSourceUrl(target, true)
                                    sourceUrl = ""
                                }
                            },
                            enabled = !sourcesBusy && sourceUrl.isNotBlank(),
                            modifier = Modifier.weight(1f)
                        ) {
                            Text(if (sourcesBusy) "拉取中…" else "导入并订阅")
                        }
                        OutlinedButton(
                            onClick = {
                                val target = sourceUrl.trim()
                                if (target.isNotEmpty()) {
                                    onImportSourceUrl(target, false)
                                    sourceUrl = ""
                                }
                            },
                            enabled = !sourcesBusy && sourceUrl.isNotBlank()
                        ) {
                            Text("仅导入")
                        }
                    }

                    SettingSwitchRow(
                        title = "启动时自动更新订阅",
                        subtitle = "通过 ETag 增量检查已订阅音源脚本",
                        checked = sources.autoUpdateOnStart,
                        onCheckedChange = onSetSubAutoUpdate
                    )

                    if (sources.subscriptions.isNotEmpty()) {
                        HorizontalDivider()
                        Text(
                            "已订阅音源 (${sources.subscriptions.size})",
                            style = MaterialTheme.typography.labelLarge,
                            color = MaterialTheme.colorScheme.primary
                        )
                        sources.subscriptions.forEach { sub ->
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                verticalAlignment = Alignment.CenterVertically
                            ) {
                                Column(modifier = Modifier.weight(1f)) {
                                    Text(
                                        text = sub.name.ifBlank { sub.file } + if (sub.version.isNotBlank()) " v${sub.version}" else "",
                                        style = MaterialTheme.typography.bodyMedium,
                                        fontWeight = FontWeight.Medium,
                                        maxLines = 1,
                                        overflow = TextOverflow.Ellipsis
                                    )
                                    Text(
                                        text = sub.url,
                                        style = MaterialTheme.typography.bodySmall,
                                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                                        maxLines = 1,
                                        overflow = TextOverflow.Ellipsis
                                    )
                                    if (sub.lastStatus.isNotBlank()) {
                                        Text(
                                            text = "${sub.updatedText} · ${sub.lastStatus}",
                                            style = MaterialTheme.typography.labelSmall,
                                            color = if (sub.lastOk) MaterialTheme.colorScheme.onSurfaceVariant else MaterialTheme.colorScheme.error,
                                            maxLines = 1,
                                            overflow = TextOverflow.Ellipsis
                                        )
                                    }
                                }
                                IconButton(onClick = { onUpdateSubscription(sub.id) }, enabled = !sourcesBusy) {
                                    Icon(Icons.Default.Refresh, contentDescription = "更新订阅")
                                }
                                IconButton(onClick = { onRemoveSubscription(sub.id) }, enabled = !sourcesBusy) {
                                    Icon(Icons.Default.Delete, contentDescription = "取消订阅", tint = MaterialTheme.colorScheme.error)
                                }
                            }
                        }
                    }

                    if (sources.sources.isNotEmpty()) {
                        HorizontalDivider()
                        Text(
                            "已加载脚本 (${sources.sources.size})",
                            style = MaterialTheme.typography.labelLarge,
                            color = MaterialTheme.colorScheme.onSurfaceVariant
                        )
                        sources.sources.forEach { src ->
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                verticalAlignment = Alignment.CenterVertically
                            ) {
                                Column(modifier = Modifier.weight(1f)) {
                                    Text(
                                        text = src.name.ifBlank { src.filename } + if (src.version.isNotBlank()) " v${src.version}" else "",
                                        style = MaterialTheme.typography.bodyMedium,
                                        color = if (src.ok) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.error,
                                        maxLines = 1,
                                        overflow = TextOverflow.Ellipsis
                                    )
                                    if (!src.ok && src.error.isNotBlank()) {
                                        Text(src.error, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.error)
                                    } else if (src.author.isNotBlank()) {
                                        Text("作者：${src.author}", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                                    }
                                }
                                if (src.ok) {
                                    IconButton(onClick = { onRemoveSource(src.file) }) {
                                        Icon(Icons.Default.Delete, contentDescription = "移除音源", tint = MaterialTheme.colorScheme.onSurfaceVariant)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // ---- 3. 播放与外观 ----
        item {
            Card(
                shape = RoundedCornerShape(16.dp),
                colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surface)
            ) {
                Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    Text("播放与外观", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.Bold)

                    Text("目标音质", style = MaterialTheme.typography.labelLarge)
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        listOf(0 to "标准 128k", 1 to "高品 320k", 2 to "无损 FLAC").forEach { (q, label) ->
                            FilterChip(
                                selected = prefs.quality == q,
                                onClick = { onUpdatePrefs { it.copy(quality = q) } },
                                label = { Text(label) }
                            )
                        }
                    }

                    Text("音源解析策略", style = MaterialTheme.typography.labelLarge)
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        FilterChip(
                            selected = prefs.lanePref == 0,
                            onClick = { onUpdatePrefs { it.copy(lanePref = 0) } },
                            label = { Text("第三方音源优先") }
                        )
                        FilterChip(
                            selected = prefs.lanePref == 1,
                            onClick = { onUpdatePrefs { it.copy(lanePref = 1) } },
                            label = { Text("自带接口优先") }
                        )
                    }

                    SettingSwitchRow(
                        title = "智能按平台切换音源",
                        subtitle = "自动路由各平台可用音源脚本",
                        checked = prefs.smartSwitch,
                        onCheckedChange = { on -> onUpdatePrefs { it.copy(smartSwitch = on) } }
                    )

                    SettingSwitchRow(
                        title = "深色主题",
                        subtitle = "关闭后切换为浅色界面",
                        checked = prefs.darkTheme,
                        onCheckedChange = { on -> onUpdatePrefs { it.copy(darkTheme = on) } }
                    )

                    HorizontalDivider()
                    Text(
                        "Aino Player Android v${BuildConfig.VERSION_NAME} · 复用 C++ QuickJS / WebDAV 核心",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant
                    )
                }
            }
        }
    }
}

@Composable
private fun SettingSwitchRow(
    title: String,
    subtitle: String,
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit
) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween
    ) {
        Column(modifier = Modifier.weight(1f).padding(end = 12.dp)) {
            Text(title, style = MaterialTheme.typography.bodyMedium, fontWeight = FontWeight.Medium)
            Text(subtitle, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        Switch(checked = checked, onCheckedChange = onCheckedChange)
    }
}
