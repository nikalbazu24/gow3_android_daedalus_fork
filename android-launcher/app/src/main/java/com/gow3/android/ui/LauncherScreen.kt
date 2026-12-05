package com.gow3.android.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gow3.android.R
import com.gow3.android.data.LogManager
import com.gow3.android.data.SaveManager
import com.gow3.android.feature.about.AboutScreen
import com.gow3.android.feature.home.HomeScreen
import com.gow3.android.feature.settings.GeneralSettingsScreen
import com.gow3.android.feature.mods.ModsScreen
import com.gow3.android.feature.diagnostics.ThorDiagnosticsScreen
import com.gow3.android.ui.components.LauncherColors

private enum class LauncherTab { HOME, MODS, DIAGNOSTICS, SETTINGS, ABOUT }

@Composable
internal fun LauncherScreen(
    onStartGame: () -> Unit,
    onCompileAot: () -> Unit,
    aotBusy: Boolean,
    aotPercent: Int,
    aotMessage: Int?,
    onChooseGameFolder: () -> Unit,
    onChooseUpdateFolder: () -> Unit,
    onInstallBasePkg: () -> Unit,
    onInstallUpdatePkg: () -> Unit,
    pkgInstallBusy: Boolean,
    pkgInstallMessage: String?,
    pkgGeneration: Int,
    saves: SaveManager,
    logs: LogManager,
    onChangeLanguage: (String) -> Unit,
) {
    var selectedTab by remember { mutableIntStateOf(LauncherTab.HOME.ordinal) }
    val tab = if (aotBusy) LauncherTab.HOME else LauncherTab.entries[selectedTab]

    Scaffold(
        containerColor = Color.Transparent,
        topBar = {
            if (aotBusy || aotMessage != null) {
                Column(Modifier.fillMaxWidth().background(LauncherColors.backgroundBottom)
                    .padding(horizontal = 16.dp, vertical = 10.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    if (aotBusy) {
                        Text(stringResource(R.string.aot_progress, aotPercent),
                            color = LauncherColors.gold, fontWeight = FontWeight.Bold, fontSize = 14.sp)
                        Box(Modifier.fillMaxWidth().height(5.dp).clip(RoundedCornerShape(3.dp))
                            .background(LauncherColors.navSurface)) {
                            Box(Modifier.fillMaxWidth(aotPercent.coerceIn(0,100) / 100f)
                                .height(5.dp).background(LauncherColors.gold))
                        }
                    } else if (aotMessage != null) {
                        Text(stringResource(aotMessage), color = LauncherColors.gold, fontSize = 13.sp)
                    }
                }
            }
        },
        bottomBar = { BottomNavigation(tab) { if (!aotBusy) selectedTab = it.ordinal } },
    ) { innerPadding ->
        Box(
            modifier = Modifier
                .fillMaxSize()
                .padding(innerPadding),
        ) {
            Image(
                painter = painterResource(R.drawable.bg_wallpaper),
                contentDescription = null,
                modifier = Modifier.fillMaxSize(),
                contentScale = ContentScale.Crop,
            )
            Box(
                modifier = Modifier
                    .fillMaxSize()
                    .background(Brush.radialGradient(listOf(LauncherColors.backgroundTop.copy(alpha = 0.83f), LauncherColors.backgroundBottom.copy(alpha = 0.95f)), radius = 950f)),
            )
            when (tab) {
                LauncherTab.HOME -> HomeScreen(onStartGame, onCompileAot, onChooseGameFolder,
                    onChooseUpdateFolder, onInstallBasePkg, onInstallUpdatePkg, pkgInstallBusy, aotBusy,
                    pkgInstallMessage, pkgGeneration, onChangeLanguage)
                LauncherTab.MODS -> ModsScreen()
                LauncherTab.DIAGNOSTICS -> ThorDiagnosticsScreen(logs)
                LauncherTab.SETTINGS -> GeneralSettingsScreen(saves, logs, onChangeLanguage)
                LauncherTab.ABOUT -> AboutScreen(saves, logs, onChangeLanguage)
            }
        }
    }
}

@Composable
private fun BottomNavigation(selectedTab: LauncherTab, onTabSelected: (LauncherTab) -> Unit) {
    Box(
        modifier = Modifier
            .fillMaxWidth()
            .background(LauncherColors.backgroundBottom)
            .navigationBarsPadding(),
        contentAlignment = Alignment.Center,
    ) {
        Row(
            modifier = Modifier
                .widthIn(max = 620.dp)
                .background(LauncherColors.backgroundBottom)
                .padding(horizontal = 6.dp, vertical = 8.dp)
                .clip(RoundedCornerShape(16.dp))
                .background(LauncherColors.navSurface)
                .border(BorderStroke(1.dp, LauncherColors.gold.copy(alpha = 0.35f)), RoundedCornerShape(16.dp))
                .padding(4.dp),
            horizontalArrangement = Arrangement.SpaceEvenly,
        ) {
            NavItem(LauncherTab.HOME, selectedTab == LauncherTab.HOME, stringResource(R.string.nav_home), R.drawable.ic_home, onTabSelected)
            NavItem(LauncherTab.MODS, selectedTab == LauncherTab.MODS, stringResource(R.string.nav_mods), R.drawable.ic_tune, onTabSelected)
            NavItem(LauncherTab.DIAGNOSTICS, selectedTab == LauncherTab.DIAGNOSTICS, stringResource(R.string.thor_nav_diagnostics), R.drawable.ic_frames, onTabSelected)
            NavItem(LauncherTab.SETTINGS, selectedTab == LauncherTab.SETTINGS, stringResource(R.string.nav_settings), R.drawable.ic_settings, onTabSelected)
            NavItem(LauncherTab.ABOUT, selectedTab == LauncherTab.ABOUT, stringResource(R.string.nav_about), R.drawable.ic_info, onTabSelected)
        }
    }

}

@Composable
private fun RowScope.NavItem(
    tab: LauncherTab,
    selected: Boolean,
    label: String,
    icon: Int,
    onTabSelected: (LauncherTab) -> Unit,
) {
    Column(
        modifier = Modifier
            .weight(1f)
            .height(52.dp)
            .clip(RoundedCornerShape(12.dp))
            .background(if (selected) LauncherColors.crimson else Color.Transparent)
            .clickable { onTabSelected(tab) },
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        Image(painterResource(icon), contentDescription = null, modifier = Modifier.size(22.dp),
            colorFilter = ColorFilter.tint(if (selected) LauncherColors.textPrimary else LauncherColors.gold))
        Text(label, color = if (selected) LauncherColors.textPrimary else LauncherColors.textMuted, fontSize = 10.sp, fontWeight = if (selected) FontWeight.Bold else FontWeight.Medium, letterSpacing = 0.3.sp, maxLines = 1)
    }
}
