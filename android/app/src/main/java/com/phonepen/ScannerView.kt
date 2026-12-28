package com.phonepen

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.ImageFormat
import android.hardware.camera2.CameraAccessException
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CaptureRequest
import android.hardware.camera2.params.OutputConfiguration
import android.hardware.camera2.params.SessionConfiguration
import android.media.ImageReader
import android.os.Handler
import android.os.HandlerThread
import android.view.SurfaceHolder
import android.view.SurfaceView
import com.google.zxing.BinaryBitmap
import com.google.zxing.PlanarYUVLuminanceSource
import com.google.zxing.ReaderException
import com.google.zxing.common.HybridBinarizer
import com.google.zxing.qrcode.QRCodeReader

private const val W = 1280
private const val H = 720

/** Camera preview that reads QR codes on the phone itself. Needs the camera permission. Runs while it is on screen. */
class ScannerView(context: Context, private val onText: (String) -> Unit, private val onError: () -> Unit) :
    SurfaceView(context), SurfaceHolder.Callback {
    private var thread: HandlerThread? = null
    private var camera: CameraDevice? = null // camera thread only, like everything below
    private var images: ImageReader? = null
    private val qr = QRCodeReader()

    init {
        holder.setFixedSize(W, H)
        holder.addCallback(this)
    }

    /** As large as fits, in the camera's shape for the way the phone is held. */
    override fun onMeasure(widthSpec: Int, heightSpec: Int) {
        val screen = resources.displayMetrics
        val upright = screen.heightPixels > screen.widthPixels
        val ratio = if (upright) H.toFloat() / W else W.toFloat() / H
        val height = minOf(screen.heightPixels * 0.55f, screen.widthPixels * 0.7f / ratio)
        setMeasuredDimension((height * ratio).toInt(), height.toInt())
    }

    override fun surfaceCreated(h: SurfaceHolder) {}

    override fun surfaceChanged(h: SurfaceHolder, format: Int, width: Int, height: Int) {
        if (thread != null || width != W || height != H) return
        val t = HandlerThread("camera").also { it.start() }
        thread = t
        val handler = Handler(t.looper)
        handler.post { try { open(handler) } catch (_: CameraAccessException) { fail() } catch (_: SecurityException) { fail() } catch (_: IllegalArgumentException) { fail() } }
    }

    override fun surfaceDestroyed(h: SurfaceHolder) {
        val t = thread ?: return
        thread = null
        Handler(t.looper).post { camera?.close(); images?.close(); camera = null; images = null; t.quitSafely() }
        t.join(2000) // the camera must let go of the surface before it goes away
    }

    private fun fail() { post(onError) }

    @SuppressLint("MissingPermission") // MainActivity asks before showing this view
    private fun open(handler: Handler) {
        val manager = context.getSystemService(CameraManager::class.java)
        val back = manager.cameraIdList.minByOrNull { // the first back camera, else whatever there is
            if (manager.getCameraCharacteristics(it).get(CameraCharacteristics.LENS_FACING) == CameraCharacteristics.LENS_FACING_BACK) 0 else 1
        } ?: return fail()
        val reader = ImageReader.newInstance(W, H, ImageFormat.YUV_420_888, 2)
        images = reader
        reader.setOnImageAvailableListener({ read(it) }, handler)
        manager.openCamera(back, object : CameraDevice.StateCallback() {
            override fun onOpened(c: CameraDevice) {
                if (thread == null) return c.close() // closed again while the camera was starting
                camera = c
                try { preview(c, reader, handler) } catch (_: CameraAccessException) { fail() } catch (_: IllegalArgumentException) { fail() }
            }
            override fun onDisconnected(c: CameraDevice) { c.close(); camera = null; fail() }
            override fun onError(c: CameraDevice, code: Int) { c.close(); camera = null; fail() }
        }, handler)
    }

    private fun preview(c: CameraDevice, reader: ImageReader, handler: Handler) {
        val surfaces = listOf(holder.surface, reader.surface)
        val request = c.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW).apply {
            surfaces.forEach(::addTarget)
            set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE)
        }.build()
        c.createCaptureSession(SessionConfiguration(SessionConfiguration.SESSION_REGULAR, surfaces.map(::OutputConfiguration), handler::post,
            object : CameraCaptureSession.StateCallback() {
                override fun onConfigured(s: CameraCaptureSession) {
                    try { s.setRepeatingRequest(request, null, handler) } catch (_: CameraAccessException) { fail() } catch (_: IllegalStateException) {} // closed meanwhile
                }
                override fun onConfigureFailed(s: CameraCaptureSession) = fail()
            }))
    }

    private fun read(r: ImageReader) {
        val image = r.acquireLatestImage() ?: return
        val text = image.use {
            val y = it.planes[0]
            val bytes = ByteArray(y.buffer.remaining()).also(y.buffer::get)
            if (bytes.size < y.rowStride * (H - 1) + W) return
            // The last row may be shorter than the others in the camera's buffer.
            val source = PlanarYUVLuminanceSource(bytes.copyOf(y.rowStride * H), y.rowStride, H, 0, 0, W, H, false)
            try { qr.decode(BinaryBitmap(HybridBinarizer(source))).text } catch (_: ReaderException) { null }
        } ?: return
        post { onText(text) }
    }
}
