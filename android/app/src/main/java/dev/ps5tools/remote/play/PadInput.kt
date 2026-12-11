package dev.ps5tools.remote.play

import android.view.InputDevice
import android.view.InputEvent
import android.view.KeyEvent
import android.view.MotionEvent
import kotlin.math.abs
import kotlin.math.roundToInt

object NativeButton {
    const val CROSS = 1 shl 0
    const val CIRCLE = 1 shl 1
    const val SQUARE = 1 shl 2
    const val TRIANGLE = 1 shl 3
    const val UP = 1 shl 4
    const val DOWN = 1 shl 5
    const val LEFT = 1 shl 6
    const val RIGHT = 1 shl 7
    const val L1 = 1 shl 8
    const val R1 = 1 shl 9
    const val L3 = 1 shl 10
    const val R3 = 1 shl 11
    const val OPTIONS = 1 shl 12
    const val CREATE = 1 shl 13
    const val PS = 1 shl 14
    const val TOUCHPAD = 1 shl 15
}

data class NativePad(val buttons: Int = 0, val lx: Int = 0, val ly: Int = 0, val rx: Int = 0, val ry: Int = 0, val l2: Int = 0, val r2: Int = 0)

data class HardPad(
    val buttons: Int = 0,
    val air: Int = 0,
    val l2Button: Boolean = false,
    val r2Button: Boolean = false,
    val lx: Float = 0f,
    val ly: Float = 0f,
    val rx: Float = 0f,
    val ry: Float = 0f,
    val l2: Float = 0f,
    val r2: Float = 0f,
    val hatX: Float = 0f,
    val hatY: Float = 0f,
)

object PadInput {
    private val touchMap = mapOf(
        PadButton.CROSS to NativeButton.CROSS,
        PadButton.CIRCLE to NativeButton.CIRCLE,
        PadButton.SQUARE to NativeButton.SQUARE,
        PadButton.TRIANGLE to NativeButton.TRIANGLE,
        PadButton.UP to NativeButton.UP,
        PadButton.DOWN to NativeButton.DOWN,
        PadButton.LEFT to NativeButton.LEFT,
        PadButton.RIGHT to NativeButton.RIGHT,
        PadButton.L1 to NativeButton.L1,
        PadButton.R1 to NativeButton.R1,
        PadButton.L3 to NativeButton.L3,
        PadButton.R3 to NativeButton.R3,
        PadButton.OPTIONS to NativeButton.OPTIONS,
        PadButton.CREATE to NativeButton.CREATE,
        PadButton.PS to NativeButton.PS,
        PadButton.TOUCHPAD to NativeButton.TOUCHPAD,
    )

    val keyMap = mapOf(
        KeyEvent.KEYCODE_BUTTON_A to NativeButton.CROSS,
        KeyEvent.KEYCODE_BUTTON_B to NativeButton.CIRCLE,
        KeyEvent.KEYCODE_BUTTON_X to NativeButton.SQUARE,
        KeyEvent.KEYCODE_BUTTON_Y to NativeButton.TRIANGLE,
        KeyEvent.KEYCODE_DPAD_UP to NativeButton.UP,
        KeyEvent.KEYCODE_DPAD_DOWN to NativeButton.DOWN,
        KeyEvent.KEYCODE_DPAD_LEFT to NativeButton.LEFT,
        KeyEvent.KEYCODE_DPAD_RIGHT to NativeButton.RIGHT,
        KeyEvent.KEYCODE_BUTTON_L1 to NativeButton.L1,
        KeyEvent.KEYCODE_BUTTON_R1 to NativeButton.R1,
        KeyEvent.KEYCODE_BUTTON_THUMBL to NativeButton.L3,
        KeyEvent.KEYCODE_BUTTON_THUMBR to NativeButton.R3,
        KeyEvent.KEYCODE_BUTTON_START to NativeButton.OPTIONS,
        KeyEvent.KEYCODE_BUTTON_SELECT to NativeButton.CREATE,
        KeyEvent.KEYCODE_BUTTON_MODE to NativeButton.PS,
    )

    private const val DEAD = 0.08f

    fun touchBits(p: PadState): Int = touchMap.entries.fold(0) { acc, (b, n) -> if (p.pressed(b)) acc or n else acc }

    fun stick(v: Float): Int = (v.coerceIn(-1f, 1f).let { if (abs(it) < DEAD) 0f else it } * 32767f).roundToInt()

    fun trigger(v: Float): Int = (v.coerceIn(0f, 1f) * 255f).roundToInt()

    private fun hatBits(x: Float, y: Float): Int {
        var b = 0
        if (x < -0.5f) b = b or NativeButton.LEFT
        if (x > 0.5f) b = b or NativeButton.RIGHT
        if (y < -0.5f) b = b or NativeButton.UP
        if (y > 0.5f) b = b or NativeButton.DOWN
        return b
    }

    private fun pick(a: Float, b: Float): Float = if (abs(a) >= abs(b)) a else b

    fun combine(touch: PadState, hard: HardPad): NativePad {
        val air = PadState(buttons = hard.air)
        val l2 = maxOf(if (touch.pressed(PadButton.L2) || air.pressed(PadButton.L2)) 1f else touch.l2, if (hard.l2Button) 1f else hard.l2)
        val r2 = maxOf(if (touch.pressed(PadButton.R2) || air.pressed(PadButton.R2)) 1f else touch.r2, if (hard.r2Button) 1f else hard.r2)
        return NativePad(
            buttons = touchBits(touch) or touchBits(air) or hard.buttons or hatBits(hard.hatX, hard.hatY),
            lx = stick(pick(touch.lx, hard.lx)),
            ly = stick(pick(touch.ly, hard.ly)),
            rx = stick(pick(touch.rx, hard.rx)),
            ry = stick(pick(touch.ry, hard.ry)),
            l2 = trigger(l2),
            r2 = trigger(r2),
        )
    }

    fun isGamepad(e: InputEvent): Boolean {
        val s = e.source
        return s and InputDevice.SOURCE_GAMEPAD == InputDevice.SOURCE_GAMEPAD ||
            s and InputDevice.SOURCE_JOYSTICK == InputDevice.SOURCE_JOYSTICK
    }

    fun key(hard: HardPad, e: KeyEvent): HardPad? {
        val down = when (e.action) {
            KeyEvent.ACTION_DOWN -> true
            KeyEvent.ACTION_UP -> false
            else -> return null
        }
        return when (e.keyCode) {
            KeyEvent.KEYCODE_BUTTON_L2 -> hard.copy(l2Button = down)
            KeyEvent.KEYCODE_BUTTON_R2 -> hard.copy(r2Button = down)
            else -> {
                val bit = keyMap[e.keyCode] ?: return null
                hard.copy(buttons = if (down) hard.buttons or bit else hard.buttons and bit.inv())
            }
        }
    }

    fun motion(hard: HardPad, e: MotionEvent): HardPad = hard.copy(
        lx = e.getAxisValue(MotionEvent.AXIS_X),
        ly = e.getAxisValue(MotionEvent.AXIS_Y),
        rx = e.getAxisValue(MotionEvent.AXIS_Z),
        ry = e.getAxisValue(MotionEvent.AXIS_RZ),
        l2 = maxOf(e.getAxisValue(MotionEvent.AXIS_LTRIGGER), e.getAxisValue(MotionEvent.AXIS_BRAKE)),
        r2 = maxOf(e.getAxisValue(MotionEvent.AXIS_RTRIGGER), e.getAxisValue(MotionEvent.AXIS_GAS)),
        hatX = e.getAxisValue(MotionEvent.AXIS_HAT_X),
        hatY = e.getAxisValue(MotionEvent.AXIS_HAT_Y),
    )
}

object GamepadRouter {
    @Volatile
    var sink: ((InputEvent) -> Boolean)? = null

    fun dispatch(e: InputEvent): Boolean =
        (PadInput.isGamepad(e) || e is KeyEvent && AirTrigger.of(e) != null) && sink?.invoke(e) == true
}
