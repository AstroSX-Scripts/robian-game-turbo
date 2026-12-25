package com.yassernull.robiangameturbo.ui.dialogs

import androidx.annotation.StringRes
import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import com.yassernull.robiangameturbo.R

/** The app's two languages. */
private val languages = listOf("en", "ar")

/** A language named in its own language. */
@StringRes
internal fun languageName(language: String): Int = if (language == "ar") R.string.language_ar else R.string.language_en

@Composable
fun languagePickerDialog(
    selectedLanguage: String,
    onLanguageSelected: (String) -> Unit,
    onDismiss: () -> Unit,
) {
    choicePickerDialog(
        title = stringResource(R.string.settings_language),
        options = languages.map { it to stringResource(languageName(it)) },
        selected = selectedLanguage,
        onSelected = onLanguageSelected,
        onDismiss = onDismiss,
    )
}
