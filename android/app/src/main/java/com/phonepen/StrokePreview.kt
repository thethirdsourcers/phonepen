package com.phonepen

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.view.View

/** A sample stroke on a scrap of paper, as thick as it will be on the page. */
class StrokePreview(context: Context) : View(context) {
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeCap = Paint.Cap.ROUND }
    private val path = Path()

    fun show(width: Float, ink: Int) {
        paint.strokeWidth = width
        paint.color = ink
        invalidate()
    }

    override fun onDraw(canvas: Canvas) {
        canvas.drawColor(Color.WHITE)
        val w = width.toFloat()
        val h = height.toFloat()
        path.rewind()
        path.moveTo(w * 0.18f, h * 0.55f)
        path.cubicTo(w * 0.4f, h * 0.1f, w * 0.6f, h * 0.95f, w * 0.82f, h * 0.45f)
        canvas.drawPath(path, paint)
    }
}
