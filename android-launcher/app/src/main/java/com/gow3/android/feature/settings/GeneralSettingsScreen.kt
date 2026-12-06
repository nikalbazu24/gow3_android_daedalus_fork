package com.gow3.android.feature.settings

import android.widget.Toast
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gow3.android.data.FrameGenStorage
import com.gow3.android.data.SaveManager
import com.gow3.android.data.SaveArchive
import com.gow3.android.data.SaveResult
import com.gow3.android.data.LogManager
import com.gow3.android.data.LogArchive
import com.gow3.android.data.LogResult
import com.gow3.android.feature.about.SaveCard
import com.gow3.android.feature.about.LogCard
import androidx.compose.runtime.DisposableEffect
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import com.gow3.android.feature.home.GpuDriverCard
import com.gow3.android.feature.about.LanguageSetting
import com.gow3.android.R
import ro.cobrabm.fexdroid.ControllerStyle
import androidx.compose.foundation.layout.Row
import androidx.compose.ui.Alignment
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.draw.clip
import com.gow3.android.data.Gow3Ini
import androidx.compose.ui.res.stringResource
import com.gow3.android.ui.components.LauncherColors
import com.gow3.android.ui.components.ScreenColumn

@Composable
internal fun GeneralSettingsScreen(saves: SaveManager, logs: LogManager,
    onChangeLanguage: (String) -> Unit) {
    val context = LocalContext.current
    val bionic = ro.cobrabm.fexdroid.GpuDriverManager.supported(context)
    val iniFile = remember(context) { java.io.File(context.filesDir, "gow3port/gow3.ini") }
    var ini by remember { mutableStateOf(Gow3Ini.read(iniFile)) }
    val gameplayPrefs = remember(context) {
        context.getSharedPreferences("gow3", android.content.Context.MODE_PRIVATE)
    }
    var directGame by remember(context) {
        mutableStateOf(gameplayPrefs.getBoolean("launch_direct_game", false))
    }
    var legacyCommandCopy by remember(context) {
        mutableStateOf(gameplayPrefs.getBoolean("thor_legacy_command_copy", false))
    }
    var mobileController by remember(context) {
        mutableStateOf(gameplayPrefs.getBoolean("controller_overlay", false))
    }
    var controllerStyle by remember(context) { mutableStateOf(ControllerStyle.read(context)) }
    var controllerLabels by remember(context) {
        mutableStateOf(gameplayPrefs.getBoolean("overlay_button_labels", true))
    }
    var hasSaves by remember { mutableStateOf(SaveArchive.hasSaves(saves.savedataDir())) }
    var hasLogs by remember { mutableStateOf(LogArchive.hasLogs(logs.logsDir())) }
    fun refresh() {
        hasSaves = SaveArchive.hasSaves(saves.savedataDir())
        hasLogs = LogArchive.hasLogs(logs.logsDir())
    }
    val lifecycleOwner = LocalLifecycleOwner.current
    DisposableEffect(lifecycleOwner) {
        val observer = LifecycleEventObserver { _, event ->
            if (event == Lifecycle.Event.ON_RESUME) {
                refresh()
                ini = Gow3Ini.read(iniFile)
                mobileController = gameplayPrefs.getBoolean("controller_overlay", false)
                controllerStyle = ControllerStyle.read(context)
                controllerLabels = gameplayPrefs.getBoolean("overlay_button_labels", true)
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose { lifecycleOwner.lifecycle.removeObserver(observer) }
    }
    fun showResult(message: String) {
        Toast.makeText(context, message, Toast.LENGTH_LONG).show()
    }
    val storage = remember(context) { FrameGenStorage(context) }
    var dllInstalled by remember { mutableStateOf(storage.hasDll()) }
    val importer = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) {
            val ok = storage.importDll(uri)
            dllInstalled = storage.hasDll()
            Toast.makeText(context, if (ok) context.getString(R.string.settings_framegen_import_ok)
                    else context.getString(R.string.settings_framegen_import_failed),
                    Toast.LENGTH_LONG).show()
        }
    }
    ScreenColumn {
        Text(stringResource(R.string.settings_title), color = LauncherColors.textPrimary,
            fontFamily = FontFamily.Serif, fontWeight = FontWeight.Bold, fontSize = 24.sp)
        Text(stringResource(R.string.settings_language_section), color = LauncherColors.gold, fontSize = 15.sp, fontWeight = FontWeight.Bold)
        LanguageSetting(onChangeLanguage)
        GameLanguageSetting()

        if (com.gow3.android.BuildConfig.THOR_NATIVE_STABILITY &&
            !ro.cobrabm.fexdroid.GpuDriverManager.useMaliRuntime(context)) {
            Text(stringResource(R.string.thor_stability_section), color = LauncherColors.gold,
                fontSize = 15.sp, fontWeight = FontWeight.Bold)
            GameplayPreferenceSwitch(
                stringResource(R.string.thor_stability_legacy_title),
                stringResource(R.string.thor_stability_legacy_desc), legacyCommandCopy
            ) { checked ->
                if (gameplayPrefs.edit().putBoolean("thor_legacy_command_copy", checked).commit())
                    legacyCommandCopy = checked
                else showResult(context.getString(R.string.settings_save_failed))
            }
        }

        if (com.gow3.android.BuildConfig.THOR_INDEPENDENT) {
            val compatibilitySettings = listOf(
                Triple("stale_readback", R.string.thor_stale_readback, R.string.thor_stale_readback_desc),
                Triple("async_shaders", R.string.thor_async_shaders, R.string.thor_async_shaders_desc),
            )
            Text(stringResource(R.string.thor_graphics_compatibility), color = LauncherColors.gold,
                fontSize = 15.sp, fontWeight = FontWeight.Bold)
            for ((key, titleRes, descriptionRes) in compatibilitySettings) {
                if (key == "stale_readback" && ini["deferred_readback"] == "0") continue
                GameplayPreferenceSwitch(
                    stringResource(titleRes), stringResource(descriptionRes), ini[key] != "0"
                ) { checked ->
                    val changes = mapOf(key to if (checked) "1" else "0")
                    if (Gow3Ini.write(iniFile, changes))
                        ini = ini + changes
                    else showResult(context.getString(R.string.settings_save_failed))
                }
            }
        }

        Text(stringResource(R.string.settings_gameplay_section), color = LauncherColors.gold,
            fontSize = 15.sp, fontWeight = FontWeight.Bold)
        GameplayPreferenceSwitch(
            stringResource(R.string.settings_fullscreen_title),
            stringResource(R.string.settings_fullscreen_desc),
            ini["android_fullscreen"] == "1"
        ) { checked ->
            val value = if (checked) "1" else "0"
            if (Gow3Ini.write(iniFile, mapOf("android_fullscreen" to value)))
                ini = ini + ("android_fullscreen" to value)
            else showResult(context.getString(R.string.settings_save_failed))
        }
        GameplayPreferenceSwitch(
            stringResource(R.string.settings_direct_game_title),
            stringResource(R.string.settings_direct_game_desc), directGame
        ) { checked ->
            if (gameplayPrefs.edit().putBoolean("launch_direct_game", checked).commit())
                directGame = checked
            else showResult(context.getString(R.string.settings_save_failed))
        }
        GameplayPreferenceSwitch(
            stringResource(R.string.settings_mobile_controller_title),
            stringResource(R.string.settings_mobile_controller_desc), mobileController
        ) { checked ->
            if (gameplayPrefs.edit().putBoolean("controller_overlay", checked).commit())
                mobileController = checked
            else showResult(context.getString(R.string.settings_save_failed))
        }
        Column(Modifier.fillMaxWidth()
            .clip(RoundedCornerShape(12.dp)).background(LauncherColors.surface)
            .border(BorderStroke(1.dp,LauncherColors.gold.copy(alpha=.5f)),RoundedCornerShape(12.dp))
            .padding(14.dp), verticalArrangement=Arrangement.spacedBy(8.dp)) {
            Text(stringResource(R.string.controller_style_title),color=LauncherColors.textPrimary,
                fontWeight=FontWeight.SemiBold,fontSize=14.sp)
            Text(stringResource(R.string.controller_style_desc),color=LauncherColors.textMuted,fontSize=12.sp)
            Row(Modifier.fillMaxWidth(),horizontalArrangement=Arrangement.spacedBy(8.dp)) {
                listOf(ControllerStyle.ACTIONS to R.string.controller_style_actions,
                    ControllerStyle.CLASSIC to R.string.controller_style_classic).forEach { (value,label) ->
                    val active=controllerStyle==value
                    Text(stringResource(label),color=LauncherColors.textPrimary,fontWeight=FontWeight.SemiBold,
                        textAlign=TextAlign.Center,modifier=Modifier.weight(1f)
                            .clip(RoundedCornerShape(8.dp))
                            .background(if(active) LauncherColors.crimson else LauncherColors.navSurface)
                            .border(BorderStroke(1.dp,LauncherColors.gold.copy(alpha=if(active) .9f else .3f)),RoundedCornerShape(8.dp))
                            .clickable {
                                if(ControllerStyle.set(context,value)) controllerStyle=value
                                else showResult(context.getString(R.string.settings_save_failed))
                            }.padding(vertical=12.dp))
                }
            }
        }
        GameplayPreferenceSwitch(
            stringResource(R.string.settings_controller_labels_title),
            stringResource(R.string.settings_controller_labels_desc), controllerLabels,
            enabled = mobileController && controllerStyle == ControllerStyle.ACTIONS
        ) { checked ->
            if (gameplayPrefs.edit().putBoolean("overlay_button_labels", checked).commit())
                controllerLabels = checked
            else showResult(context.getString(R.string.settings_save_failed))
        }
        Text(stringResource(R.string.settings_hud_section), color = LauncherColors.gold, fontSize = 15.sp, fontWeight = FontWeight.Bold)
        androidx.compose.foundation.layout.Row(
            Modifier.fillMaxWidth().background(LauncherColors.surface, RoundedCornerShape(12.dp))
                .border(BorderStroke(1.dp, LauncherColors.gold.copy(alpha = .5f)),
                    RoundedCornerShape(12.dp)).padding(14.dp),
            verticalAlignment = androidx.compose.ui.Alignment.CenterVertically,
        ) {
            Text(stringResource(R.string.settings_hud_label), Modifier.weight(1f),
                color = LauncherColors.textPrimary, fontSize = 14.sp)
            androidx.compose.material3.Switch(checked = ini["show_fps"] == "1", onCheckedChange = { value ->
                if (Gow3Ini.write(iniFile, mapOf("show_fps" to if (value) "1" else "0")))
                    ini = ini + ("show_fps" to if (value) "1" else "0")
                else showResult(context.getString(R.string.settings_hud_save_failed))
            })
        }
        Text(stringResource(R.string.settings_driver_section), color = LauncherColors.gold, fontSize = 15.sp, fontWeight = FontWeight.Bold)
        GpuDriverCard()
        Text(stringResource(R.string.settings_saves_section), color = LauncherColors.gold, fontSize = 15.sp, fontWeight = FontWeight.Bold)
        SaveCard(
            hasSaves = hasSaves,
            onExport = {
                saves.launchExport { result ->
                    when (result) {
                        is SaveResult.Success -> showResult(result.message)
                        is SaveResult.Failed -> showResult(result.message)
                        SaveResult.Cancelled -> Unit
                    }
                    refresh()
                }
            },
            onImport = {
                saves.launchImport { result ->
                    when (result) {
                        is SaveResult.Success -> showResult(result.message)
                        is SaveResult.Failed -> showResult(result.message)
                        SaveResult.Cancelled -> Unit
                    }
                    refresh()
                }
            },
        )
        LogCard(hasLogs = hasLogs, onExport = {
            logs.launchExport { result ->
                when (result) {
                    is LogResult.Success -> showResult(result.message)
                    is LogResult.Failed -> showResult(result.message)
                    LogResult.Cancelled -> Unit
                }
                refresh()
            }
        })
        if (bionic) {
            Column(
                modifier = Modifier.fillMaxWidth()
                    .background(LauncherColors.surface, RoundedCornerShape(12.dp))
                    .border(BorderStroke(1.dp, LauncherColors.gold.copy(alpha = 0.5f)),
                            RoundedCornerShape(12.dp))
                    .padding(16.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Text(stringResource(R.string.settings_framegen_title), color = LauncherColors.textPrimary,
                    fontWeight = FontWeight.Bold)
                Text(if (dllInstalled) stringResource(R.string.settings_framegen_ready)
                     else stringResource(R.string.settings_framegen_missing),
                    color = LauncherColors.textMuted, fontSize = 12.sp)
                Text(stringResource(R.string.settings_framegen_import),
                    modifier = Modifier.fillMaxWidth()
                        .background(LauncherColors.crimson, RoundedCornerShape(8.dp))
                        .clickable { importer.launch(arrayOf("*/*")) }
                        .padding(14.dp),
                    color = LauncherColors.textPrimary, fontWeight = FontWeight.Bold)
                Text(stringResource(R.string.settings_framegen_notice),
                    color = LauncherColors.textMuted, fontSize = 12.sp)
            }
        } else {
            Text(stringResource(R.string.settings_framegen_bionic_only),
                 color = LauncherColors.textMuted, fontSize = 13.sp)
        }
    }
}

@Composable
private fun GameplayPreferenceSwitch(
    title: String,
    description: String,
    checked: Boolean,
    enabled: Boolean = true,
    onCheckedChange: (Boolean) -> Unit,
) {
    androidx.compose.foundation.layout.Row(
        modifier = Modifier.fillMaxWidth()
            .background(LauncherColors.surface, RoundedCornerShape(12.dp))
            .border(BorderStroke(1.dp, LauncherColors.gold.copy(alpha = 0.5f)),
                RoundedCornerShape(12.dp))
            .padding(14.dp),
        verticalAlignment = androidx.compose.ui.Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(1f)) {
            Text(title, color = LauncherColors.textPrimary, fontSize = 14.sp)
            Text(description, color = LauncherColors.textMuted, fontSize = 12.sp)
        }
        androidx.compose.material3.Switch(
            checked = checked, onCheckedChange = onCheckedChange, enabled = enabled
        )
    }
}

@Composable
private fun GameLanguageSetting() {
    val context = LocalContext.current
    val prefs = context.getSharedPreferences("gow3", android.content.Context.MODE_PRIVATE)
    var language by remember { mutableStateOf(prefs.getString("game_language", "1")) }
    Column(Modifier.fillMaxWidth().background(LauncherColors.surface, RoundedCornerShape(12.dp)).padding(14.dp)) {
        Text(stringResource(R.string.thor_game_language), color = LauncherColors.gold)
        Text(stringResource(R.string.thor_game_language_note), color = LauncherColors.textMuted, fontSize = 12.sp)
        listOf(
            "1" to R.string.thor_game_lang_en,
            "3" to R.string.thor_game_lang_es_es,
            "20" to R.string.thor_game_lang_es_419,
            "7" to R.string.thor_game_lang_pt_pt,
            "17" to R.string.thor_game_lang_pt_br,
        ).forEach { (value, labelRes) ->
            Row(Modifier.fillMaxWidth().clickable {
                if (prefs.edit().putString("game_language",value).commit()) language=value
            }, verticalAlignment = androidx.compose.ui.Alignment.CenterVertically) {
                androidx.compose.material3.RadioButton(selected=language==value, onClick={
                    if (prefs.edit().putString("game_language",value).commit()) language=value
                })
                Text(stringResource(labelRes), color = LauncherColors.textPrimary)
            }
        }
    }
}
