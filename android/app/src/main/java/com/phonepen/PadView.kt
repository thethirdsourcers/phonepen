package com.phonepen

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.view.MotionEvent
import android.view.View

/** A blank pad. It only reports the pen to the Mac (protocol: docs/README.md), which owns the ink and the tools. */
class PadView(context: Context) : View(context) {
    var send: (String) -> Unit = {}
    var onSize: (String) -> Unit = {}
    var onPen: (down: Boolean) -> Unit = {}

    /** When the pen last touched or hovered, in uptime milliseconds. */
    var lastPen = 0L
        private set

    /** Shape of the page or Mac screen the pen maps to; outlined so you know where its edges are. */
    var aspect = 0f
        set(v) { field = v; invalidate() }

    private val outline = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = 3f; color = Color.rgb(58, 58, 62) }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        if (w > 0 && h > 0) onSize("s $w $h")
    }

    override fun onDraw(canvas: Canvas) {
        if (aspect <= 0f) return
        val w = minOf(width.toFloat(), height * aspect)
        val h = w / aspect
        val x = (width - w) / 2
        val y = (height - h) / 2
        canvas.drawRoundRect(x + 2, y + 2, x + w - 2, y + h - 2, 28f, 28f, outline)
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(e: MotionEvent): Boolean {
        if (e.getToolType(0) == MotionEvent.TOOL_TYPE_FINGER) return false // palm rejection
        lastPen = e.eventTime
        // Some Samsung versions report 211-213 instead of down/up/move while the S Pen button is held.
        when (if (e.action in 211..213) e.action - 211 else e.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                requestUnbufferedDispatch(e) // full pen sample rate instead of once per frame
                val button = e.buttonState and (MotionEvent.BUTTON_STYLUS_PRIMARY or MotionEvent.BUTTON_SECONDARY) != 0 ||
                    e.action == 211 || e.getToolType(0) == MotionEvent.TOOL_TYPE_ERASER
                send("d ${e.x} ${e.y} ${e.pressure} ${if (button) 1 else 0}")
                onPen(true)
            }
            MotionEvent.ACTION_MOVE -> moves(e)
            MotionEvent.ACTION_UP -> { moves(e); send("u"); onPen(false) }
            MotionEvent.ACTION_CANCEL -> { send("u"); onPen(false) }
        }
        return true
    }

    private fun moves(e: MotionEvent) {
        for (h in 0 until e.historySize) send("m ${e.getHistoricalX(h)} ${e.getHistoricalY(h)} ${e.getHistoricalPressure(h)}")
        send("m ${e.x} ${e.y} ${e.pressure}")
    }

    /** Pen held above the screen. */
    override fun onHoverEvent(e: MotionEvent): Boolean {
        if (e.getToolType(0) == MotionEvent.TOOL_TYPE_FINGER) return false
        lastPen = e.eventTime
        send(if (e.actionMasked == MotionEvent.ACTION_HOVER_EXIT) "h" else "h ${e.x} ${e.y}")
        return true
    }
}
