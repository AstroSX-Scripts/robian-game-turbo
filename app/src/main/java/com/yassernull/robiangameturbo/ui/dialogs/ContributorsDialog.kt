// The names of the app's contributors
package com.yassernull.robiangameturbo.ui.dialogs

import androidx.compose.foundation.layout.Column
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Person
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.data.models.contributors
import com.yassernull.robiangameturbo.ui.components.appDialog

@Composable
internal fun contributorsDialog(onDismiss: () -> Unit) {
    appDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.settings_contributors)) },
        text = {
            Column {
                contributors.forEach { name ->
                    ListItem(headlineContent = { Text(name) }, leadingContent = { Icon(Icons.Default.Person, null) })
                }
            }
        },
        confirmButton = {
            TextButton(onClick = onDismiss) { Text(stringResource(R.string.action_ok)) }
        },
    )
}
