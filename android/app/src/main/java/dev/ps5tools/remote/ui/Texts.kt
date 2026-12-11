package dev.ps5tools.remote.ui

import androidx.annotation.StringRes
import dev.ps5tools.remote.R
import dev.ps5tools.remote.tailnet.NodeState
import dev.ps5tools.remote.tailnet.TailnetCodes

@StringRes
fun stateLabel(state: NodeState): Int = when (state) {
    NodeState.STOPPED -> R.string.node_state_off
    NodeState.CONNECTING -> R.string.state_connecting
    NodeState.NEEDS_LOGIN -> R.string.state_needs_login
    NodeState.WAIT_APPROVAL -> R.string.state_wait_approval
    NodeState.RUNNING -> R.string.state_running
    NodeState.PAUSED -> R.string.state_paused
    NodeState.BACKOFF -> R.string.state_backoff
    NodeState.SIGNED_OUT -> R.string.state_signed_out
}

@StringRes
fun tailnetError(code: Int): Int = when (code) {
    TailnetCodes.E_AUTH -> R.string.error_signin_declined
    TailnetCodes.E_SIGNED_OUT -> R.string.error_signed_out
    TailnetCodes.E_STATE -> R.string.error_storage
    TailnetCodes.E_IO, TailnetCodes.E_TIMEOUT, TailnetCodes.E_TLS, TailnetCodes.E_DNS, TailnetCodes.E_HTTP -> R.string.error_network
    else -> R.string.error_remote
}
