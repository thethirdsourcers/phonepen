package com.phonepen

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Rect
import android.view.MotionEvent
import android.view.View
import java.util.concurrent.Executors
import kotlin.math.roundToInt

/**
 * Reports the pen to the computer (protocol: README.md), which owns the ink and the tools, and shows the ink it sends back.
 * The stroke under the pen is drawn here at once, and replaced by the computer's when that arrives.
 */
class PadView(context: Context) : View(context) {
    var send: (String) -> Unit = {}
    var onSize: (String) -> Unit = {}
    var onPen: (down: Boolean) -> Unit = {}

    /** Where the page is, for what goes under it. */
    var onPage: (Rect) -> Unit = {}

    /** The computer's screen is underneath instead of black. */
    var overScreen = false
        set(v) { if (field == v) return; field = v; painter.onBlack = !v; workerPainter.onBlack = !v; redraw(); invalidate() }

    /** When the pen last touched or hovered, in uptime milliseconds. */
    var lastPen = 0L
        private set

    /** Shape of the page or screen the pen maps to; outlined so you know where its edges are. */
    var aspect = 0f
        set(v) { if (field == v) return; field = v; tellPage(); redraw(); invalidate() }

    /** What the pen leaves behind, null if nothing: with the eraser or as a mouse. */
    class Nib(val rgb: Int, val highlighter: Boolean, val width: Float)
    var nib: Nib? = null

    private class Live(val nib: Nib) { var pts = FloatArray(600); var size = 0 } // in page units
    private var live: Live? = null
    private val waiting = ArrayList<Live>() // finished here, not yet back from the computer
    private var page: InkPage? = null
    private var picture: Bitmap? = null
    private val worker = Executors.newSingleThreadExecutor()
    private val painter = InkPainter()       // drawing thread
    private val workerPainter = InkPainter() // worker

    private val outline = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = 3f; color = Color.rgb(58, 58, 62) }

    // The page sits centred on the pad with its own proportions.
    private val pageW get() = minOf(width.toFloat(), height * aspect)
    private val left get() = (width - pageW) / 2
    private val top get() = (height - pageW / aspect) / 2
    private val scale get() = page?.let { pageW / it.width } ?: 1f

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        if (w <= h) return // upright only while scanning a code
        onSize("s $w $h")
        post(::tellPage) // changing the layout isn't possible from here
        redraw()
    }

    private fun tellPage() {
        if (aspect > 0f && width > height) onPage(Rect(left.roundToInt(), top.roundToInt(), (left + pageW).roundToInt(), (top + pageW / aspect).roundToInt()))
    }

    private fun redraw() { page?.let { show(InkPage(it.strokes, -1, it.width)) } }

    fun show(new: InkPage?) {
        page = new
        if (new == null) { picture = null; waiting.clear(); worker.execute { drawn = null }; return invalidate() }
        if (aspect <= 0f || width <= height) return
        val w = pageW.toInt().coerceAtLeast(1)
        val h = (pageW / aspect).toInt().coerceAtLeast(1)
        val k = scale
        worker.execute {
            val b = workerPainter.picture(new, drawn, w, h, k)
            drawn = b
            post {
                if (page == null) return@post // disconnected meanwhile
                picture = b
                repeat(minOf(maxOf(new.added, 0), waiting.size)) { waiting.removeAt(0) }
                invalidate()
            }
        }
    }
    private var drawn: Bitmap? = null // worker only

    override fun onDraw(canvas: Canvas) {
        if (aspect <= 0f) return
        val h = pageW / aspect
        picture?.let { canvas.drawBitmap(it, left, top, null) }
        if (!overScreen) canvas.drawRoundRect(left + 2, top + 2, left + pageW - 2, top + h - 2, 28f, 28f, outline)
        if (live == null && waiting.isEmpty()) return
        canvas.save()
        canvas.translate(left, top)
        canvas.scale(scale, scale)
        for (s in waiting) painter.draw(canvas, s.nib.rgb, s.nib.highlighter, s.pts, s.size)
        live?.let { painter.draw(canvas, it.nib.rgb, it.nib.highlighter, it.pts, it.size) }
        canvas.restore()
    }

    private fun add(x: Float, y: Float, pressure: Float) {
        val s = live ?: return
        if (s.size + 3 > s.pts.size) s.pts = s.pts.copyOf(s.pts.size * 2)
        val k = scale
        s.pts[s.size] = ((x - left) / k).coerceIn(0f, pageW / k)
        s.pts[s.size + 1] = ((y - top) / k).coerceIn(0f, pageW / aspect / k)
        // The same rule as the computer's inkWidth(); the nib's width is the one at 0.4 pressure.
        s.pts[s.size + 2] = when {
            s.nib.highlighter -> s.nib.width
            pressure <= 0 && s.size > 0 -> s.pts[s.size - 1]
            else -> s.nib.width * (3 + 14 * pressure.coerceIn(0f, 1f)) / 8.6f
        }
        s.size += 3
        invalidate()
    }

    private fun lift() {
        send("u")
        onPen(false)
        val s = live ?: return
        live = null
        waiting.add(s)
        postDelayed({ if (waiting.remove(s)) invalidate() }, 1000) // the computer didn't keep it, or doesn't send ink yet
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
                live = if (button) null else nib?.let(::Live)
                add(e.x, e.y, e.pressure)
                onPen(true)
            }
            MotionEvent.ACTION_MOVE -> moves(e)
            MotionEvent.ACTION_UP -> { moves(e); lift() }
            MotionEvent.ACTION_CANCEL -> lift()
        }
        return true
    }

    private fun moves(e: MotionEvent) {
        for (h in 0 until e.historySize) move(e.getHistoricalX(h), e.getHistoricalY(h), e.getHistoricalPressure(h))
        move(e.x, e.y, e.pressure)
    }

    private fun move(x: Float, y: Float, pressure: Float) {
        send("m $x $y $pressure")
        add(x, y, pressure)
    }

    /** Pen held above the screen. */
    override fun onHoverEvent(e: MotionEvent): Boolean {
        if (e.getToolType(0) == MotionEvent.TOOL_TYPE_FINGER) return false
        lastPen = e.eventTime
        send(if (e.actionMasked == MotionEvent.ACTION_HOVER_EXIT) "h" else "h ${e.x} ${e.y}")
        return true
    }
}
