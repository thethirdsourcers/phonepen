package com.phonepen

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ComposeShader
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.PorterDuff
import android.graphics.Shader
import android.view.MotionEvent
import android.view.View

/** Picks any colour: hues in the strip at the bottom, their shades above. */
class ColorView(context: Context, private val onPick: (rgb: Int) -> Unit) : View(context) {
    private val hsv = floatArrayOf(0f, 1f, 1f)
    private var onStrip = false
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val ring = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; color = Color.WHITE; setShadowLayer(4f, 0f, 0f, Color.BLACK) }
    private val u = resources.displayMetrics.density
    private val shades get() = height - 48 * u // the strip is 36 high, 12 below the shades

    init { contentDescription = "Any colour" }

    fun show(rgb: Int) {
        if (isPressed || rgb and 0xFFFFFF == Color.HSVToColor(hsv) and 0xFFFFFF) return // keeps the hue of greys
        Color.colorToHSV(rgb, hsv)
        invalidate()
    }

    override fun onDraw(c: Canvas) {
        val w = width.toFloat()
        val r = 10 * u
        paint.shader = ComposeShader(
            LinearGradient(0f, 0f, w, 0f, Color.WHITE, Color.HSVToColor(floatArrayOf(hsv[0], 1f, 1f)), Shader.TileMode.CLAMP),
            LinearGradient(0f, 0f, 0f, shades, Color.WHITE, Color.BLACK, Shader.TileMode.CLAMP), PorterDuff.Mode.MULTIPLY)
        c.drawRoundRect(0f, 0f, w, shades, r, r, paint)
        paint.shader = LinearGradient(0f, 0f, w, 0f, IntArray(7) { Color.HSVToColor(floatArrayOf(it * 60f % 360, 1f, 1f)) }, null, Shader.TileMode.CLAMP)
        c.drawRoundRect(0f, height - 36 * u, w, height.toFloat(), r, r, paint)
        ring.strokeWidth = 3 * u
        c.drawCircle((hsv[1] * w).coerceIn(r, w - r), ((1 - hsv[2]) * shades).coerceIn(r, shades - r), 9 * u, ring)
        c.drawCircle((hsv[0] / 360 * w).coerceIn(r, w - r), height - 18 * u, 9 * u, ring)
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(e: MotionEvent): Boolean {
        val x = (e.x / width).coerceIn(0f, 1f)
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> { isPressed = true; onStrip = e.y > height - 42 * u }
            MotionEvent.ACTION_CANCEL -> isPressed = false
        }
        if (onStrip) hsv[0] = x * 359.9f else { hsv[1] = x; hsv[2] = 1 - (e.y / shades).coerceIn(0f, 1f) }
        invalidate()
        if (e.actionMasked == MotionEvent.ACTION_UP) { isPressed = false; onPick(Color.HSVToColor(hsv) and 0xFFFFFF) }
        return true
    }
}
