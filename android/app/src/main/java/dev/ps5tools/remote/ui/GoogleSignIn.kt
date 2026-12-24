package dev.ps5tools.remote.ui

import android.app.Activity
import android.content.Context
import android.content.Intent
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.ActivityResult
import androidx.activity.result.IntentSenderRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.platform.LocalContext
import com.google.android.gms.auth.api.identity.AuthorizationRequest
import com.google.android.gms.auth.api.identity.AuthorizationResult
import com.google.android.gms.auth.api.identity.Identity
import com.google.android.gms.common.api.Scope
import dev.ps5tools.remote.BuildConfig

sealed interface PhoneSignInResult {
    data class Code(val code: String) : PhoneSignInResult
    data object Cancelled : PhoneSignInResult
    data object Failed : PhoneSignInResult
}

object PhoneSignIn {
    const val DRIVE_FILE = "https://www.googleapis.com/auth/drive.file"
    val available: Boolean get() = BuildConfig.GDRIVE_WEB_CLIENT_ID.isNotEmpty()

    fun request(): AuthorizationRequest = AuthorizationRequest.builder()
        .setRequestedScopes(listOf(Scope(DRIVE_FILE)))
        .requestOfflineAccess(BuildConfig.GDRIVE_WEB_CLIENT_ID, true)
        .build()

    fun fromResult(result: AuthorizationResult?): PhoneSignInResult =
        result?.serverAuthCode?.takeIf { it.isNotEmpty() }?.let { PhoneSignInResult.Code(it) } ?: PhoneSignInResult.Failed

    fun fromIntent(context: Context, resultCode: Int, data: Intent?): PhoneSignInResult {
        if (resultCode == Activity.RESULT_CANCELED) return PhoneSignInResult.Cancelled
        return runCatching { fromResult(Identity.getAuthorizationClient(context).getAuthorizationResultFromIntent(data)) }
            .getOrDefault(PhoneSignInResult.Failed)
    }
}

@Composable
fun rememberPhoneSignIn(onResult: (PhoneSignInResult) -> Unit): () -> Unit {
    val context = LocalContext.current
    val deliver by rememberUpdatedState(onResult)
    val launcher = rememberLauncherForActivityResult(ActivityResultContracts.StartIntentSenderForResult()) { r: ActivityResult ->
        deliver(PhoneSignIn.fromIntent(context, r.resultCode, r.data))
    }
    val shown = remember { booleanArrayOf(true) }
    DisposableEffect(Unit) {
        shown[0] = true
        onDispose { shown[0] = false }
    }
    return remember(context, launcher) {
        {
            Identity.getAuthorizationClient(context).authorize(PhoneSignIn.request())
                .addOnSuccessListener { result ->
                    if (!shown[0]) return@addOnSuccessListener
                    val pending = result.pendingIntent
                    if (result.hasResolution() && pending != null) {
                        launcher.launch(IntentSenderRequest.Builder(pending.intentSender).build())
                    } else {
                        deliver(PhoneSignIn.fromResult(result))
                    }
                }
                .addOnFailureListener { if (shown[0]) deliver(PhoneSignInResult.Failed) }
        }
    }
}
