package com.yassernull.nullgameturbo.ui.dialogs

import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import com.yassernull.nullgameturbo.R

/** The app's two languages, each named in its own language. */
private val languages = listOf(
    "en" to "English",
    "ar" to "العربية",
)

@Composable
fun languagePickerDialog(
    selectedLanguage: String,
    onLanguageSelected: (String) -> Unit,
    onDismiss: () -> Unit,
) {
    choicePickerDialog(
        title = stringResource(R.string.settings_language),
        options = languages,
        selected = selectedLanguage,
        onSelected = onLanguageSelected,
        onDismiss = onDismiss,
    )
}
