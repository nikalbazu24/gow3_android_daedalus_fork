package com.gow3.android.ui

import android.content.Context
import android.widget.Toast
import androidx.compose.animation.Crossfade
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import com.gow3.android.BuildConfig
import com.gow3.android.R
import com.gow3.android.data.*
import com.gow3.android.feature.about.AboutScreen
import com.gow3.android.feature.about.SaveCard
import com.gow3.android.feature.diagnostics.ThorDiagnosticsScreen
import com.gow3.android.feature.home.*
import com.gow3.android.feature.mods.ModsScreen
import com.gow3.android.feature.settings.GeneralSettingsScreen
import com.gow3.android.ui.components.LauncherColors
import com.gow3.android.ui.components.ScreenColumn
import java.io.File

private enum class LauncherTab(val title: Int, val icon: Int, val advanced: Boolean = false) {
    HOME(R.string.nav_home,R.drawable.ic_home),
    PERFORMANCE(R.string.thor_performance_nav,R.drawable.ic_frames),
    GRAPHICS(R.string.thor_graphics_nav,R.drawable.ic_fullscreen),
    DRIVERS(R.string.thor_drivers_nav,R.drawable.ic_tune,true),
    MODS(R.string.mods_title,R.drawable.ic_cheats,true),
    DIAGNOSTICS(R.string.thor_nav_diagnostics,R.drawable.ic_frames),
    ARM64(R.string.thor_arm64_title,R.drawable.ic_refresh,true),
    SAVES(R.string.thor_saves_nav,R.drawable.ic_restore,true),
    SETTINGS(R.string.nav_settings,R.drawable.ic_settings),
    ABOUT(R.string.thor_info_nav,R.drawable.ic_info)
}

@Composable
internal fun LauncherScreen(
    onStartGame: () -> Unit, onCompileAot: () -> Unit, aotBusy: Boolean, aotPercent: Int,
    aotMessage: Int?, onChooseGameFolder: () -> Unit, onChooseUpdateFolder: () -> Unit,
    onInstallBasePkg: () -> Unit, onInstallUpdatePkg: () -> Unit, pkgInstallBusy: Boolean,
    pkgInstallMessage: String?, pkgGeneration: Int, saves: SaveManager, logs: LogManager,
    onChangeLanguage: (String) -> Unit,
) {
    val context=LocalContext.current
    val prefs=context.getSharedPreferences("gow3",Context.MODE_PRIVATE)
    var selected by rememberSaveable { mutableStateOf(LauncherTab.HOME) }
    var advanced by rememberSaveable { mutableStateOf(prefs.getBoolean("thor_advanced",false)) }
    val busy=aotBusy || pkgInstallBusy
    var refresh by remember { mutableIntStateOf(0) }
    val owner=LocalLifecycleOwner.current
    DisposableEffect(owner) {
        val observer=LifecycleEventObserver { _,event -> if(event==Lifecycle.Event.ON_RESUME) refresh++ }
        owner.lifecycle.addObserver(observer)
        onDispose { owner.lifecycle.removeObserver(observer) }
    }
    val iniFile=File(context.filesDir,"gow3port/gow3.ini")
    var ini by remember(refresh,pkgGeneration) { mutableStateOf(Gow3Ini.read(File(iniFile.parentFile,"gow3.default.ini"))+Gow3Ini.read(iniFile)) }
    var popup by remember { mutableStateOf<HomePopupKind?>(null) }
    val tabs=LauncherTab.entries.filter { advanced || !it.advanced }
    fun navigate(tab: LauncherTab) { if(!busy) selected=tab }
    fun result(value: SaveResult) {
        val message=when(value) { is SaveResult.Success -> value.message; is SaveResult.Failed -> value.message; SaveResult.Cancelled -> null }
        message?.let { Toast.makeText(context,it,Toast.LENGTH_LONG).show() }; refresh++
    }
    BoxWithConstraints(Modifier.fillMaxSize().background(Brush.verticalGradient(
        listOf(LauncherColors.backgroundTop,LauncherColors.backgroundBottom)))) {
        val wide=maxWidth>=700.dp
        Column {
            Row(Modifier.fillMaxWidth().padding(horizontal=20.dp,vertical=10.dp),verticalAlignment=Alignment.CenterVertically) {
                Image(painterResource(R.drawable.ic_thor),null,Modifier.size(34.dp))
                Column(Modifier.weight(1f).padding(start=10.dp)) {
                    Text("THOR",fontWeight=FontWeight.Black,letterSpacing=4.sp,fontSize=22.sp,color=LauncherColors.textPrimary)
                    Text("PERFORMANCE EDITION · ${BuildConfig.VERSION_NAME}",fontSize=10.sp,letterSpacing=1.sp,color=LauncherColors.gold)
                }
                TextButton(enabled=!busy,onClick={
                    advanced=!advanced; prefs.edit().putBoolean("thor_advanced",advanced).apply()
                    if(!advanced && selected.advanced) selected=LauncherTab.HOME
                }) { Text(stringResource(if(advanced) R.string.thor_advanced else R.string.thor_simple)) }
            }
            if(aotBusy || aotMessage!=null) {
                Column(Modifier.fillMaxWidth().background(LauncherColors.surface).padding(12.dp)) {
                    Text(if(aotBusy) stringResource(R.string.aot_progress,aotPercent) else stringResource(aotMessage!!),color=LauncherColors.gold)
                    if(aotBusy) LinearProgressIndicator(progress={aotPercent.coerceIn(0,100)/100f},modifier=Modifier.fillMaxWidth().padding(top=8.dp))
                }
            }
            Row(Modifier.weight(1f)) {
                if(wide) Column(Modifier.width(210.dp).fillMaxHeight().verticalScroll(rememberScrollState()).padding(8.dp)) {
                    tabs.forEach { tab -> NavigationDrawerItem(
                        label={Text(stringResource(tab.title),fontSize=13.sp)},
                        selected=selected==tab,onClick={navigate(tab)},
                        icon={Icon(painterResource(tab.icon),null,Modifier.size(20.dp))},
                        modifier=Modifier.padding(vertical=2.dp),
                        colors=NavigationDrawerItemDefaults.colors(selectedContainerColor=LauncherColors.navSurface,
                            selectedTextColor=LauncherColors.gold,selectedIconColor=LauncherColors.gold)) }
                }
                Column(Modifier.weight(1f)) {
                    if(!wide) Row(Modifier.horizontalScroll(rememberScrollState()).padding(horizontal=12.dp),horizontalArrangement=Arrangement.spacedBy(8.dp)) {
                        tabs.forEach { tab -> FilterChip(selected=selected==tab,onClick={navigate(tab)},
                            enabled=!busy,label={Text(stringResource(tab.title))}) }
                    }
                    Crossfade(targetState=selected,label="thor-navigation",modifier=Modifier.weight(1f)) { tab ->
                        when(tab) {
                            LauncherTab.HOME -> ScreenColumn {
                                Text("THOR",fontSize=44.sp,fontWeight=FontWeight.Black,letterSpacing=5.sp,color=LauncherColors.textPrimary)
                                Text("GOD OF WAR III",color=LauncherColors.gold,letterSpacing=2.sp,fontSize=15.sp)
                                Text(stringResource(R.string.thor_isolation_note),color=LauncherColors.textMuted,fontSize=13.sp)
                                val folder=prefs.getString("game_dir",null)
                                Text(folder?.substringAfterLast('/') ?: stringResource(R.string.game_folder_not_selected),color=LauncherColors.textMuted)
                                Button(onClick=onStartGame,enabled=!busy && folder!=null,modifier=Modifier.fillMaxWidth().heightIn(min=60.dp),shape=RoundedCornerShape(14.dp)) {
                                    Icon(painterResource(R.drawable.ic_play),null,Modifier.size(24.dp)); Spacer(Modifier.width(12.dp)); Text(stringResource(R.string.start_game_button),fontWeight=FontWeight.Bold)
                                }
                                OutlinedButton(onClick=onChooseGameFolder,enabled=!busy,modifier=Modifier.fillMaxWidth()) { Text(stringResource(R.string.home_select_game)) }
                                if(advanced) {
                                    OutlinedButton(onClick=onChooseUpdateFolder,enabled=!busy,modifier=Modifier.fillMaxWidth()) { Text(stringResource(R.string.home_select_update)) }
                                    OutlinedButton(onClick=onInstallBasePkg,enabled=!busy,modifier=Modifier.fillMaxWidth()) { Text(stringResource(R.string.home_install_pkg)) }
                                    OutlinedButton(onClick=onInstallUpdatePkg,enabled=!busy,modifier=Modifier.fillMaxWidth()) { Text(stringResource(R.string.home_install_update_pkg)) }
                                }
                                pkgInstallMessage?.let { Text(it,color=LauncherColors.textMuted) }
                                OutlinedButton(onClick={navigate(LauncherTab.DIAGNOSTICS)},enabled=!busy,modifier=Modifier.fillMaxWidth()) { Text(stringResource(R.string.thor_nav_diagnostics)) }
                            }
                            LauncherTab.PERFORMANCE -> ScreenColumn {
                                SectionTitle(R.string.thor_performance_nav)
                                Text(stringResource(R.string.fps_target_description),color=LauncherColors.textMuted)
                                Button(onClick={popup=HomePopupKind.FPS}) { Text(stringResource(R.string.popup_fps_title)) }
                                FrameGenerationCard(enabled=!busy)
                            }
                            LauncherTab.GRAPHICS -> ScreenColumn {
                                SectionTitle(R.string.thor_graphics_nav)
                                Text(stringResource(R.string.param_render_resolution_desc),color=LauncherColors.textMuted)
                                Button(onClick={popup=HomePopupKind.VIDEO}) { Text(stringResource(R.string.popup_video_title)) }
                                Row(verticalAlignment=Alignment.CenterVertically) {
                                    Text(stringResource(R.string.home_swap_rb),Modifier.weight(1f),color=LauncherColors.textPrimary)
                                    Switch(checked=ini["swap_rb"]=="1",enabled=!busy,onCheckedChange={value ->
                                        if(Gow3Ini.write(iniFile,mapOf("swap_rb" to if(value) "1" else "0"))) ini=ini+("swap_rb" to if(value) "1" else "0")
                                    })
                                }
                                Text(stringResource(R.string.home_swap_rb_hint),color=LauncherColors.textMuted)
                            }
                            LauncherTab.DRIVERS -> ScreenColumn { SectionTitle(R.string.thor_drivers_nav); GpuDriverCard() }
                            LauncherTab.MODS -> Column {
                                Row(Modifier.padding(horizontal=20.dp),horizontalArrangement=Arrangement.spacedBy(8.dp)) {
                                    TextButton(onClick={popup=HomePopupKind.MODS}) { Text(stringResource(R.string.home_mods_action)) }
                                    TextButton(onClick={popup=HomePopupKind.CHEATS}) { Text(stringResource(R.string.popup_cheats_title)) }
                                }
                                Box(Modifier.weight(1f)) { ModsScreen() }
                            }
                            LauncherTab.DIAGNOSTICS -> ThorDiagnosticsScreen(logs)
                            LauncherTab.ARM64 -> ScreenColumn {
                                SectionTitle(R.string.thor_arm64_title)
                                Text(stringResource(R.string.thor_arm64_description),color=LauncherColors.textMuted)
                                Button(onClick=onCompileAot,enabled=!busy) { Text(stringResource(R.string.home_compile_aot)) }
                                OutlinedButton(onClick={navigate(LauncherTab.DIAGNOSTICS)},enabled=!busy) { Text(stringResource(R.string.thor_nav_diagnostics)) }
                            }
                            LauncherTab.SAVES -> ScreenColumn {
                                SectionTitle(R.string.thor_saves_nav)
                                SaveCard(hasSaves=SaveArchive.hasSaves(saves.savedataDir()),onExport={saves.launchExport(::result)},onImport={saves.launchImport(::result)})
                            }
                            LauncherTab.SETTINGS -> GeneralSettingsScreen(saves,logs,onChangeLanguage)
                            LauncherTab.ABOUT -> AboutScreen(saves,logs,onChangeLanguage)
                        }
                    }
                }
            }
        }
    }
    popup?.let { kind -> HomePopup(kind,ini,{ values ->
        val saved=Gow3Ini.write(iniFile,values); if(saved) ini=ini+values; saved
    },close={popup=null}) }
}

@Composable
private fun SectionTitle(title: Int) { Text(stringResource(title),color=LauncherColors.textPrimary,fontSize=26.sp,fontWeight=FontWeight.Bold) }
