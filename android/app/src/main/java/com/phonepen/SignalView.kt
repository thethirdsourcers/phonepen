package com.phonepen

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.view.View

/** How good the connection to the computer is: bars like a phone's own signal, and the time there and back. */
class SignalView(context: Context) : View(context) {
    var ms = 0 // 0 while not known
        set(v) { field = v; contentDescription = if (v > 0) "Connection $bars of 4, $v milliseconds" else null; invalidate() }

    /** The same limits as on the computer. */
    private val bars get() = when { ms < 20 -> 4; ms < 40 -> 3; ms < 80 -> 2; else -> 1 }
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)

    override fun onDraw(c: Canvas) {
        if (ms <= 0) return
        val u = resources.displayMetrics.density
        val color = when (bars) { 1 -> 0xFFE5605E.toInt(); 2 -> 0xFFE0A82E.toInt(); else -> 0xFF4CAF6E.toInt() }
        for (i in 0 until 4) {
            paint.color = if (i < bars) color else Color.rgb(70, 70, 74)
            c.drawRoundRect(i * 6 * u, (14 - i * 3.5f) * u, (i * 6 + 4) * u, 18 * u, u, u, paint)
        }
        paint.color = Color.LTGRAY
        paint.textSize = 14 * u
        c.drawText("$ms ms", 31 * u, 16.5f * u, paint)
    }
}
