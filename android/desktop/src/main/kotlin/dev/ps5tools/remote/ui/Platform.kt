package dev.ps5tools.remote.ui

import androidx.compose.runtime.Composable
import java.util.Locale

@Composable
fun rememberAnimationsOn(): Boolean = true

@Composable
fun currentLocale(): Locale = Locale.getDefault()
