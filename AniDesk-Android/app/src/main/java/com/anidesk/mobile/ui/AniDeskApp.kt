package com.anidesk.mobile.ui

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.DateRange
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material.icons.filled.Star
import androidx.compose.material3.Icon
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.lifecycle.viewmodel.compose.viewModel
import com.anidesk.mobile.ui.player.PlayerRequest
import com.anidesk.mobile.ui.discover.DiscoverScreen
import com.anidesk.mobile.ui.discover.DiscoverViewModel
import com.anidesk.mobile.ui.library.LibraryKind
import com.anidesk.mobile.ui.library.LibraryScreen
import com.anidesk.mobile.ui.library.LibraryViewModel
import com.anidesk.mobile.ui.player.PlaybackViewModel
import com.anidesk.mobile.ui.player.PlayerScreen
import com.anidesk.mobile.ui.settings.SettingsScreen
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope

enum class AppTab(val label: String, val icon: ImageVector) {
    Following("追番", Icons.Filled.Star),
    Backlog("补番", Icons.Filled.DateRange),
    Discover("发现", Icons.Filled.Search),
    Settings("设置", Icons.Filled.Settings),
}

@Composable
fun AniDeskApp() {
    var currentTab by rememberSaveable { mutableStateOf(AppTab.Following) }
    val libraryViewModel: LibraryViewModel = viewModel()
    val discoverViewModel: DiscoverViewModel = viewModel()
    val playbackViewModel: PlaybackViewModel = viewModel()
    var playerRequest by remember { mutableStateOf<PlayerRequest?>(null) }
    val scope = rememberCoroutineScope()

    val activePlayer = playerRequest
    if (activePlayer != null) {
        PlayerScreen(
            request = activePlayer,
            onClose = {
                playerRequest = null
                scope.launch {
                    delay(700)
                    libraryViewModel.refresh(force = false)
                }
            },
        )
        return
    }

    Scaffold(
        bottomBar = {
            NavigationBar {
                AppTab.entries.forEach { tab ->
                    NavigationBarItem(
                        selected = currentTab == tab,
                        onClick = { currentTab = tab },
                        icon = { Icon(tab.icon, contentDescription = tab.label) },
                        label = { Text(tab.label) },
                    )
                }
            }
        },
    ) { padding ->
        Box(modifier = Modifier.fillMaxSize().padding(padding)) {
            when (currentTab) {
                AppTab.Following -> LibraryScreen(
                    kind = LibraryKind.Following,
                    viewModel = libraryViewModel,
                    playbackViewModel = playbackViewModel,
                    onOpenSettings = { currentTab = AppTab.Settings },
                    onPlay = { playerRequest = it },
                )
                AppTab.Backlog -> LibraryScreen(
                    kind = LibraryKind.Backlog,
                    viewModel = libraryViewModel,
                    playbackViewModel = playbackViewModel,
                    onOpenSettings = { currentTab = AppTab.Settings },
                    onPlay = { playerRequest = it },
                )
                AppTab.Discover -> DiscoverScreen(
                    viewModel = discoverViewModel,
                    libraryViewModel = libraryViewModel,
                    playbackViewModel = playbackViewModel,
                    onOpenSettings = { currentTab = AppTab.Settings },
                    onPlay = { playerRequest = it },
                )
                AppTab.Settings -> SettingsScreen()
            }
        }
    }
}