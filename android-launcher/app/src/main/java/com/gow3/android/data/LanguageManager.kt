package com.gow3.android.data

import android.content.Context
import android.content.res.Resources
import com.gow3.android.BuildConfig
import java.util.Locale

/** Application language is independent of the game's system language. */
internal object LanguageManager {
    const val PREF_NAME = "gow3"
    const val KEY_LANGUAGE = "language"
    const val FOLLOW_SYSTEM = "system"
    const val ZH = "zh"
    const val EN = "en"
    const val PT = "pt"
    const val ES = "es"
    fun read(context: Context): String {
        val default = if (BuildConfig.THOR_INDEPENDENT) ES else FOLLOW_SYSTEM
        return context.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE)
            .getString(KEY_LANGUAGE, default)?.takeIf { it in listOf(FOLLOW_SYSTEM, EN, PT, ES) } ?: default
    }
    fun set(context: Context, value: String) {
        if (value in listOf(FOLLOW_SYSTEM, EN, PT, ES))
            context.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE)
                .edit().putString(KEY_LANGUAGE, value).apply()
    }
    fun resolve(context: Context): Locale = when (val language = read(context)) {
        FOLLOW_SYSTEM -> when (Resources.getSystem().configuration.locales[0].language) {
            PT -> Locale("pt", "BR")
            ES -> Locale("es")
            else -> Locale.ENGLISH
        }
        PT -> Locale("pt", "BR")
        ES -> Locale("es")
        else -> Locale.ENGLISH
    }
}
