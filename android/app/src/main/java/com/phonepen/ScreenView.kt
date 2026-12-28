package com.phonepen

import android.content.Context
import android.media.MediaCodec
import android.media.MediaCodecInfo.CodecCapabilities.FEATURE_LowLatency
import android.media.MediaCodecList
import android.media.MediaFormat
import android.os.Handler
import android.os.HandlerThread
import android.os.Process
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import java.nio.ByteBuffer
import java.util.concurrent.CountDownLatch

/** One picture of the computer's screen; [taken] tells the computer there is room for another. */
class Picture(val data: ByteArray, val taken: () -> Unit)

/** Shows the computer's screen under the ink. [onReady]: there is a place to show it. [onFail]: this phone can't play it. */
class ScreenView(context: Context, private val onReady: () -> Unit, private val onFail: () -> Unit) : SurfaceView(context), SurfaceHolder.Callback {
    private val thread = HandlerThread("screen", Process.THREAD_PRIORITY_DISPLAY).apply { start() }
    private val work = Handler(thread.looper) // everything below is only used on it
    private var surface: Surface? = null
    private var codec: MediaCodec? = null
    private val waiting = ArrayDeque<Picture>()
    private val free = ArrayDeque<Int>() // the decoder's empty buffers

    init { holder.addCallback(this) }

    /** From any thread. */
    fun show(p: Picture) { work.post { guarded { take(p) } } }

    /** After a new connection: the computer has to start over. */
    fun restart() { if (holder.surface?.isValid == true) onReady() }

    fun close() { thread.quitSafely() }

    override fun surfaceCreated(h: SurfaceHolder) {
        work.post { surface = h.surface }
        onReady()
    }

    override fun surfaceChanged(h: SurfaceHolder, format: Int, width: Int, height: Int) {}

    override fun surfaceDestroyed(h: SurfaceHolder) {
        val done = CountDownLatch(1)
        if (work.post { release(); surface = null; done.countDown() }) done.await() // the decoder mustn't draw on it any more once we return
    }

    private fun guarded(action: () -> Unit) {
        // The video comes from the other side: a broken one ends the video, not the app. Decoder errors are IllegalStateExceptions.
        try { action() } catch (_: RuntimeException) { failed() } catch (_: java.io.IOException) { failed() }
    }

    private fun failed() { release(); post(onFail) }

    private fun release() {
        val c = codec
        codec = null
        c?.release()
        waiting.forEach { it.taken() }
        waiting.clear()
        free.clear()
    }

    private fun take(p: Picture) {
        val b = ByteBuffer.wrap(p.data)
        if (b.get() == 1.toByte()) {
            release()
            val w = b.short.toInt()
            val h = b.short.toInt()
            val settings = ByteArray(b.short.toInt()).also(b::get)
            require(w in 16..4096 && h in 16..4096)
            surface?.let { start(w, h, settings, it) }
        }
        if (codec == null) return p.taken()
        waiting.add(p)
        feed()
    }

    private fun start(w: Int, h: Int, settings: ByteArray, on: Surface) {
        val format = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h)
        val codecs = MediaCodecList(MediaCodecList.REGULAR_CODECS)
        format.setFeatureEnabled(FEATURE_LowLatency, true)
        val quick = codecs.findDecoderForFormat(format)
        format.setFeatureEnabled(FEATURE_LowLatency, false)
        val name = quick ?: codecs.findDecoderForFormat(format) ?: throw IllegalArgumentException("no decoder")
        format.setByteBuffer("csd-0", ByteBuffer.wrap(settings))
        format.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, MOST)
        // Our pictures come in order, but nothing in the video says so. Without this, Qualcomm's decoder waits for 8 more before it shows one:
        // 274 ms instead of 10 on a Galaxy S24 Ultra. Other makers' decoders ignore it.
        format.setInteger("vendor.qti-ext-dec-picture-order.enable", 1)
        if (quick != null) format.setInteger(MediaFormat.KEY_LOW_LATENCY, 1)
        val c = MediaCodec.createByCodecName(name)
        codec = c
        c.setCallback(object : MediaCodec.Callback() {
            override fun onInputBufferAvailable(from: MediaCodec, i: Int) { if (from === codec) guarded { free.add(i); feed() } }
            override fun onOutputBufferAvailable(from: MediaCodec, i: Int, info: MediaCodec.BufferInfo) {
                if (from === codec) guarded { from.releaseOutputBuffer(i, true) }
            }
            override fun onError(from: MediaCodec, e: MediaCodec.CodecException) { if (from === codec) failed() }
            override fun onOutputFormatChanged(from: MediaCodec, f: MediaFormat) {}
        }, work)
        c.configure(format, on, null, 0)
        c.start()
    }

    private fun feed() {
        val c = codec ?: return
        while (waiting.isNotEmpty() && free.isNotEmpty()) {
            val p = waiting.removeFirst()
            val i = free.removeFirst()
            val from = if (p.data[0] == 1.toByte()) 7 + ByteBuffer.wrap(p.data).getShort(5) else 1
            c.getInputBuffer(i)!!.put(p.data, from, p.data.size - from)
            c.queueInputBuffer(i, 0, p.data.size - from, System.nanoTime() / 1000, 0)
            p.taken()
        }
    }

    companion object { const val MOST = 4 shl 20 } // bytes of one picture
}
