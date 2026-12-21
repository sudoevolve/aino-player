package com.aino.player

import android.Manifest
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Explore
import androidx.compose.material.icons.filled.LibraryMusic
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.core.content.ContextCompat
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.aino.player.core.Track
import com.aino.player.ui.AinoTheme
import com.aino.player.ui.AinoViewModel
import com.aino.player.ui.CreatePlaylistDialog
import com.aino.player.ui.DiscoverScreen
import com.aino.player.ui.FullPlayerOverlay
import com.aino.player.ui.LibraryScreen
import com.aino.player.ui.MiniPlayerBar
import com.aino.player.ui.PickPlaylistDialog
import com.aino.player.ui.SearchScreen
import com.aino.player.ui.SettingsScreen

class MainActivity : ComponentActivity() {
    private val vm: AinoViewModel by viewModels()

    private val requestNotifPermission = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { /* 用户拒绝也不影响播放，仅无通知栏控制 */ }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            if (ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS)
                != PackageManager.PERMISSION_GRANTED
            ) {
                requestNotifPermission.launch(Manifest.permission.POST_NOTIFICATIONS)
            }
        }
        setContent {
            AinoApp(vm)
        }
    }
}

@Composable
private fun AinoApp(vm: AinoViewModel) {
    val prefs by vm.prefs.collectAsStateWithLifecycle()
    val ready by vm.ready.collectAsStateWithLifecycle()
    val search by vm.search.collectAsStateWithLifecycle()
    val library by vm.library.collectAsStateWithLifecycle()
    val discover by vm.discover.collectAsStateWithLifecycle()
    val sources by vm.sources.collectAsStateWithLifecycle()
    val sourcesBusy by vm.sourcesBusy.collectAsStateWithLifecycle()
    val webdav by vm.webdav.collectAsStateWithLifecycle()
    val webdavBusy by vm.webdavBusy.collectAsStateWithLifecycle()
    val webdavProgress by vm.webdavProgress.collectAsStateWithLifecycle()
    val playback by vm.playback.collectAsStateWithLifecycle()

    val snackbarHostState = remember { SnackbarHostState() }
    var selectedTab by rememberSaveable { mutableIntStateOf(0) }
    var fullPlayerOpen by rememberSaveable { mutableStateOf(false) }
    var pendingPlaylistTrack by remember { mutableStateOf<Track?>(null) }
    var showCreatePlaylist by remember { mutableStateOf(false) }

    LaunchedEffect(Unit) {
        vm.toasts.collect { msg ->
            snackbarHostState.showSnackbar(msg)
        }
    }

    AinoTheme(darkTheme = prefs.darkTheme) {
        Box(modifier = Modifier.fillMaxSize()) {
            Scaffold(
                snackbarHost = { SnackbarHost(snackbarHostState) },
                bottomBar = {
                    Column {
                        if (playback.currentTrack != null) {
                            MiniPlayerBar(
                                playback = playback,
                                onExpand = { fullPlayerOpen = true },
                                onTogglePlay = { vm.player.togglePlayPause() },
                                onNext = { vm.player.skip(1) }
                            )
                        }
                        NavigationBar {
                            NavigationBarItem(
                                selected = selectedTab == 0,
                                onClick = { selectedTab = 0 },
                                icon = { Icon(Icons.Default.Search, contentDescription = "搜索") },
                                label = { Text("搜索") }
                            )
                            NavigationBarItem(
                                selected = selectedTab == 1,
                                onClick = { selectedTab = 1 },
                                icon = { Icon(Icons.Default.LibraryMusic, contentDescription = "乐库") },
                                label = { Text("乐库") }
                            )
                            NavigationBarItem(
                                selected = selectedTab == 2,
                                onClick = { selectedTab = 2 },
                                icon = { Icon(Icons.Default.Explore, contentDescription = "发现") },
                                label = { Text("发现") }
                            )
                            NavigationBarItem(
                                selected = selectedTab == 3,
                                onClick = { selectedTab = 3 },
                                icon = { Icon(Icons.Default.Settings, contentDescription = "设置") },
                                label = { Text("设置") }
                            )
                        }
                    }
                }
            ) { innerPadding ->
                Box(
                    modifier = Modifier
                        .fillMaxSize()
                        .padding(innerPadding)
                ) {
                    if (!ready) {
                        CircularProgressIndicator(modifier = Modifier.align(Alignment.Center))
                    } else {
                        when (selectedTab) {
                            0 -> SearchScreen(
                                search = search,
                                prefs = prefs,
                                library = library,
                                playback = playback,
                                onQueryChange = vm::updateSearchQuery,
                                onSearch = vm::runSearch,
                                onTogglePlatform = vm::toggleSearchPlatform,
                                onPlayTrack = { list, idx -> vm.player.playList(list, idx) },
                                onToggleFavorite = vm::toggleFavorite,
                                onAddToQueue = vm.player::addToQueue,
                                onRequestAddToPlaylist = { pendingPlaylistTrack = it }
                            )
                            1 -> LibraryScreen(
                                library = library,
                                playback = playback,
                                onPlayList = { list, idx -> vm.player.playList(list, idx) },
                                onToggleFavorite = vm::toggleFavorite,
                                onAddToQueue = vm.player::addToQueue,
                                onRequestAddToPlaylist = { pendingPlaylistTrack = it },
                                onCreatePlaylist = vm::createPlaylist,
                                onDeletePlaylist = vm::deletePlaylist,
                                onRemoveFromPlaylist = vm::removeTrackFromPlaylist
                            )
                            2 -> DiscoverScreen(
                                discover = discover,
                                library = library,
                                playback = playback,
                                onSwitchSource = vm::loadDiscover,
                                onOpenCard = vm::openDiscoverCard,
                                onCloseCard = vm::closeDiscoverCard,
                                onPlayList = { list, idx -> vm.player.playList(list, idx) },
                                onToggleFavorite = vm::toggleFavorite,
                                onAddToQueue = vm.player::addToQueue,
                                onRequestAddToPlaylist = { pendingPlaylistTrack = it }
                            )
                            else -> SettingsScreen(
                                prefs = prefs,
                                sources = sources,
                                sourcesBusy = sourcesBusy,
                                webdav = webdav,
                                webdavBusy = webdavBusy,
                                webdavProgress = webdavProgress,
                                onUpdatePrefs = vm::updatePrefs,
                                onImportSourceUrl = vm::importSourceUrl,
                                onUpdateSubscription = vm::updateSubscription,
                                onUpdateAllSubscriptions = { vm.updateAllSubscriptions(false) },
                                onRemoveSubscription = vm::removeSubscription,
                                onSetSubAutoUpdate = vm::setSubAutoUpdate,
                                onRemoveSource = vm::removeSource,
                                onUpdateWebdav = vm::updateWebdavDraft,
                                onWebdavTest = vm::webdavTest,
                                onWebdavUpload = vm::webdavUpload,
                                onWebdavDownload = vm::webdavDownload,
                                onWebdavSync = { vm.webdavSync(false) }
                            )
                        }
                    }
                }
            }

            if (fullPlayerOpen && playback.currentTrack != null) {
                FullPlayerOverlay(
                    playback = playback,
                    isFavorite = playback.currentTrack?.uid in library.favoriteUids,
                    onCollapse = { fullPlayerOpen = false },
                    onTogglePlay = { vm.player.togglePlayPause() },
                    onPrev = { vm.player.skip(-1) },
                    onNext = { vm.player.skip(1) },
                    onSeek = vm.player::seekTo,
                    onCycleMode = vm::cyclePlayMode,
                    onToggleFavorite = vm::toggleFavorite,
                    onPlayQueueIndex = vm.player::playIndex,
                    onRemoveQueueIndex = vm.player::removeFromQueue
                )
            }

            pendingPlaylistTrack?.let { track ->
                PickPlaylistDialog(
                    playlists = library.playlists,
                    onDismiss = { pendingPlaylistTrack = null },
                    onPick = { pl -> vm.addTrackToPlaylist(pl.key, pl.name, track) },
                    onCreateNew = { showCreatePlaylist = true }
                )
            }

            if (showCreatePlaylist) {
                CreatePlaylistDialog(
                    onDismiss = { showCreatePlaylist = false },
                    onCreate = vm::createPlaylist
                )
            }
        }
    }
}
