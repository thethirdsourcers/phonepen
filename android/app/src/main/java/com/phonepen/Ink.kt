package com.phonepen

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.util.Base64
import java.nio.ByteBuffer
import java.nio.ByteOrder
import org.json.JSONException
import org.json.JSONObject

/** One stroke as x, y, width triples in page units, the same as on the computer. */
class Stroke(val rgb: Int, val highlighter: Boolean, val pts: FloatArray)

/** The computer's ink after a change. [added] strokes at the end are new; -1 if anything else changed too. */
class InkPage(val strokes: List<Stroke>, val added: Int, val width: Float)

/** Follows the changes the computer sends on one connection (protocol: README.md). */
class InkReader {
    private val strokes = ArrayList<Stroke>()
    private var pieces = ArrayList<FloatArray>()
    private var before = 0
    private var onlyAdded = true
    private var numbers = 0 // held in memory

    /** The page once a change is complete, null while there is more to come. */
    fun read(m: JSONObject): InkPage? {
        when (m.getString("ink")) {
            "cut" -> {
                val at = m.getInt("at").coerceIn(0, strokes.size)
                val drop = m.getInt("drop").coerceIn(0, strokes.size - at)
                onlyAdded = drop == 0 && at == strokes.size
                strokes.subList(at, at + drop).run { numbers -= sumOf { it.pts.size }; clear() }
                before = strokes.size
            }
            "add" -> {
                val raw = ByteBuffer.wrap(Base64.decode(m.getString("pts"), Base64.NO_WRAP)).order(ByteOrder.LITTLE_ENDIAN).asFloatBuffer()
                numbers += raw.remaining()
                if (numbers > 15_000_000) throw JSONException("too much ink") // 60 MB; a full page is far below 1
                pieces.add(FloatArray(raw.remaining()).also(raw::get))
                if (m.getBoolean("more")) return null
                val pts = pieces.reduce(FloatArray::plus)
                pieces = ArrayList()
                if (pts.size < 3 || pts.size % 3 != 0) return null
                strokes.add(m.getInt("at").coerceIn(0, strokes.size), Stroke(m.getInt("rgb"), m.getBoolean("highlighter"), pts))
            }
            "show" -> {
                val width = m.getDouble("width").toFloat()
                if (!(width >= 1 && width < 1e6)) throw JSONException("width")
                return InkPage(ArrayList(strokes), if (onlyAdded) strokes.size - before else -1, width)
            }
        }
        return null
    }
}

/** Draws strokes. On black, black ink and any other too dark to see becomes white. */
class InkPainter {
    @Volatile var onBlack = true
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeCap = Paint.Cap.ROUND; strokeJoin = Paint.Join.ROUND }
    private val path = Path()

    fun draw(c: Canvas, rgb: Int, highlighter: Boolean, pts: FloatArray, size: Int = pts.size) {
        if (size < 3) return
        val dark = onBlack && maxOf(Color.red(rgb), Color.green(rgb), Color.blue(rgb)) < 0x50
        paint.color = (if (dark) 0xFFFFFF else rgb) or if (highlighter) 0x66000000 else Color.BLACK
        if (highlighter) { // one path, so overlaps don't darken
            paint.strokeWidth = pts[2]
            path.rewind()
            path.moveTo(pts[0], pts[1])
            for (i in 0 until size step 3) path.lineTo(pts[i], pts[i + 1])
            c.drawPath(path, paint)
        } else for (i in 0 until size step 3) {
            val from = maxOf(i - 3, 0)
            paint.strokeWidth = pts[i + 2]
            c.drawLine(pts[from], pts[from + 1], pts[i], pts[i + 1], paint)
        }
    }

    /** Onto [on] if there are only new pen strokes, else a new picture. */
    fun picture(page: InkPage, on: Bitmap?, w: Int, h: Int, scale: Float): Bitmap {
        val new = page.strokes.takeLast(maxOf(page.added, 0))
        val keep = on != null && on.width == w && on.height == h && page.added >= 0 && new.none { it.highlighter }
        val b = if (keep) on!! else Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        val c = Canvas(b)
        c.scale(scale, scale)
        if (keep) new.forEach { draw(c, it.rgb, false, it.pts) }
        else for (under in listOf(true, false)) for (s in page.strokes) if (s.highlighter == under) draw(c, s.rgb, under, s.pts)
        return b
    }
}
