package com.johnthefarmer.nezhaflasher

import android.annotation.SuppressLint
import android.content.Context
import android.opengl.GLSurfaceView
import android.os.Build
import android.text.InputType
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Surface
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10

/** The window's only view. Draws a frame when something changed, and a few a second otherwise. */
@SuppressLint("ViewConstructor")
class FlasherView(context: Context) : GLSurfaceView(context), GLSurfaceView.Renderer {
    private val next = Runnable { requestRender() }

    init {
        setEGLContextClientVersion(3)
        setEGLConfigChooser(8, 8, 8, 0, 0, 0)
        preserveEGLContextOnPause = true
        setRenderer(this)
        renderMode = RENDERMODE_WHEN_DIRTY
        isFocusable = true
        isFocusableInTouchMode = true
    }

    override fun onSurfaceCreated(gl: GL10?, config: EGLConfig?) = Native.surfaceCreated()

    override fun onSurfaceChanged(gl: GL10?, width: Int, height: Int) {
        Native.surfaceChanged(width, height)
        // Android runs a surface at 60 Hz on many phones unless it asks for more.
        val rate = display?.supportedModes?.maxOfOrNull { it.refreshRate } ?: return
        if (Build.VERSION.SDK_INT >= 31) holder.surface.setFrameRate(rate, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT, Surface.CHANGE_FRAME_RATE_ALWAYS)
        else if (Build.VERSION.SDK_INT >= 30) holder.surface.setFrameRate(rate, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
    }

    override fun onDrawFrame(gl: GL10?) {
        val wait = Native.frame()
        removeCallbacks(next)
        if (wait <= 0) requestRender() else postDelayed(next, wait.toLong())
    }

    private var finger = MotionEvent.INVALID_POINTER_ID

    /** Follows the first finger. Others, like a palm on the edge of the screen, are ignored. */
    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(e: MotionEvent): Boolean {
        val time = e.eventTime / 1000.0
        val index = e.findPointerIndex(finger)
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                finger = e.getPointerId(0)
                Native.touch(0, e.x, e.y, time)
            }
            MotionEvent.ACTION_MOVE -> if (index >= 0) Native.touch(2, e.getX(index), e.getY(index), time)
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> if (index >= 0 && index == e.actionIndex) {
                Native.touch(1, e.getX(index), e.getY(index), time)
                finger = MotionEvent.INVALID_POINTER_ID
            }
            MotionEvent.ACTION_CANCEL -> {
                Native.touch(3, 0f, 0f, time)
                finger = MotionEvent.INVALID_POINTER_ID
            }
        }
        requestRender()
        return true
    }

    // ---------- keyboard ----------

    private fun type(text: String) {
        Native.text(text)
        requestRender()
    }

    override fun onCheckIsTextEditor() = true

    override fun onCreateInputConnection(info: EditorInfo): InputConnection {
        // Plain letters without suggestions, so each key arrives on its own.
        info.inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD or
            InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
        info.imeOptions = EditorInfo.IME_ACTION_DONE or EditorInfo.IME_FLAG_NO_FULLSCREEN or EditorInfo.IME_FLAG_NO_EXTRACT_UI
        return object : BaseInputConnection(this, false) {
            private var composing = ""

            override fun commitText(text: CharSequence, position: Int): Boolean {
                replace(text.toString())
                composing = ""
                return true
            }

            override fun setComposingText(text: CharSequence, position: Int): Boolean {
                replace(text.toString())
                composing = text.toString()
                return true
            }

            override fun finishComposingText(): Boolean {
                composing = ""
                return true
            }

            // Keyboards that compose words send the whole word again with every key.
            private fun replace(text: String) {
                val same = composing.commonPrefixWith(text).length
                repeat(composing.length - same) { type("\b") }
                if (text.length > same) type(text.substring(same))
            }

            override fun deleteSurroundingText(before: Int, after: Int): Boolean {
                repeat(before) { type("\b") }
                return true
            }

            override fun performEditorAction(action: Int): Boolean {
                Host.showKeyboard(false)
                return true
            }
        }
    }

    override fun onKeyDown(code: Int, event: KeyEvent): Boolean {
        if (code == KeyEvent.KEYCODE_DEL) {
            type("\b")
            return true
        }
        val c = event.unicodeChar
        if (c >= 32) {
            type(String(Character.toChars(c)))
            return true
        }
        return super.onKeyDown(code, event)
    }
}
