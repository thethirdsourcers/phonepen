package com.phonepen

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.Process
import android.os.SystemClock
import android.util.Base64
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.IOException
import java.net.Inet4Address
import java.net.InetSocketAddress
import java.net.Socket
import java.security.GeneralSecurityException
import java.security.KeyFactory
import java.security.KeyPair
import java.security.KeyPairGenerator
import java.security.SecureRandom
import java.security.spec.ECGenParameterSpec
import java.security.spec.PKCS8EncodedKeySpec
import java.security.spec.X509EncodedKeySpec
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread
import kotlin.math.roundToInt
import org.json.JSONException
import org.json.JSONObject

private const val PORT = 45454
private const val SERVICE = "_phonepen._tcp"

sealed interface LinkStatus {
    /** No Mac's QR code scanned yet, or the Mac has forgotten this phone. */
    data object Unpaired : LinkStatus
    data object Searching : LinkStatus
    /** The Mac is in use by another phone. */
    data object Busy : LinkStatus
    class Connected(val state: JSONObject) : LinkStatus
}

/** Keeps one connection to the Mac: over USB (`adb reverse`) if set up, else the Mac found by Bonjour on the Wi-Fi. */
class MacLink(
    context: Context,
    private val onStatus: (LinkStatus) -> Unit,
    private val onIcon: (id: String, icon: Bitmap) -> Unit,
    private val onInk: (InkPage?) -> Unit, // null: a new connection, nothing known yet
    private val onDelay: (ms: Int) -> Unit, // there and back, about once a second
    private val onPicture: (Picture) -> Unit, // of the computer's screen; not on the UI thread
) {
    private val nsd = context.getSystemService(NsdManager::class.java)
    private val prefs = context.getSharedPreferences("link", Context.MODE_PRIVATE)
    private val ui = Handler(Looper.getMainLooper())
    private val keys by lazy { loadKeys() }
    @Volatile private var worker: Thread? = null
    @Volatile private var socket: Socket? = null
    @Volatile private var queue: LinkedBlockingQueue<String>? = null // null while not connected
    @Volatile private var padSize: String? = null
    // shortcut: with several Macs running PhonePen the last one found wins, add a picker if that happens
    @Volatile private var wifiMac: InetSocketAddress? = null
    private var discovery: Discovery? = null
    private var last: LinkStatus? = null // UI thread only

    fun send(line: String) { if ('\n' !in line) queue?.add(line) } // some hold names the computer chose: they mustn't become two
    fun setPadSize(line: String) { padSize = line; send(line) }

    private var paired: Set<String> // public keys of Macs whose QR code was scanned
        get() = prefs.getStringSet("paired", emptySet())!!
        set(v) = prefs.edit().putStringSet("paired", v).apply()

    /** Takes the text of the Mac's QR code. False if it is something else. */
    fun pair(text: String): Boolean {
        val f = text.split("|")
        if (f.size != 4 || f[0] != "PHONEPEN1") return false
        try { if (Base64.decode(f[1], Base64.NO_WRAP).size != SecureChannel.POINT) return false } catch (_: IllegalArgumentException) { return false }
        paired = paired + f[1]
        prefs.edit().putString("secret", f[2]).putString("secretFor", f[1]).putString("addresses", f[3])
            .putLong("secretUntil", System.currentTimeMillis() + 5 * 60_000).apply() // by then the computer has replaced it
        return true
    }

    fun start() {
        last = if (paired.isEmpty()) LinkStatus.Unpaired else LinkStatus.Searching
        onStatus(last!!)
        discovery = Discovery().also { nsd.discoverServices(SERVICE, NsdManager.PROTOCOL_DNS_SD, it) }
        worker = thread(name = "mac-link") { run() }
    }

    fun stop() {
        worker?.interrupt()
        worker = null
        socket?.close()
        discovery?.let { try { nsd.stopServiceDiscovery(it) } catch (_: IllegalArgumentException) {} } // never started
        discovery = null
        wifiMac = null
    }

    private fun report(from: Thread, s: LinkStatus) { ui.post {
        if (worker !== from || s === last) return@post // repeating "searching" would wipe other messages
        last = s
        // The state comes from the other side: a broken one ends the connection, not the app.
        try { onStatus(s) } catch (_: JSONException) { socket?.close() } catch (_: IllegalArgumentException) { socket?.close() }
    } }

    private fun run() {
        val me = Thread.currentThread()
        try {
            while (worker === me) {
                var reached = false
                if (paired.isEmpty()) {
                    report(me, LinkStatus.Unpaired)
                    Thread.sleep(500)
                    continue
                }
                // The QR code's addresses are for networks that block finding the Mac by name.
                val scanned = prefs.getString("addresses", "")!!.split(",").filter { a -> a.count { it == '.' } == 3 && a.all { it.isDigit() || it == '.' } }
                for (mac in (listOfNotNull(InetSocketAddress("127.0.0.1", PORT), wifiMac) + scanned.map { InetSocketAddress(it, PORT) }).distinct()) {
                    if (worker !== me) return // stopped: closing the socket only ended the last address
                    try { talk(mac, me) { reached = true } } catch (_: IOException) {} catch (_: GeneralSecurityException) {}
                    catch (_: IllegalArgumentException) {} catch (_: JSONException) {}
                }
                if (!reached) report(me, LinkStatus.Searching)
                Thread.sleep(500)
            }
        } catch (_: InterruptedException) {}
    }

    /** Returns if this isn't the paired Mac or it refuses, throws when the connection drops. */
    private fun talk(mac: InetSocketAddress, me: Thread, reached: () -> Unit) = Socket().use { s ->
        socket = s
        s.tcpNoDelay = true
        s.soTimeout = 6000 // the Mac sends something at least every 2 seconds
        s.connect(mac, 2000)
        val tooSlow = Runnable { s.close() } // something that only pretends to be the computer mustn't hold us up
        ui.postDelayed(tooSlow, 5000)
        val input = DataInputStream(s.getInputStream().buffered())
        val out = DataOutputStream(s.getOutputStream())

        val nonce = ByteArray(16).also { SecureRandom().nextBytes(it) }
        out.write("PP2 ${b64(SecureChannel.point(keys))} ${b64(nonce)} ${b64(Build.MODEL.toByteArray())}\n".toByteArray())
        val reply = readLine(input).split(" ")
        if (reply.size != 4 || reply[0] != "PP2") throw IOException("not PhonePen")
        if (reply[1] !in paired) return@use // someone else's Mac
        // A code just scanned is for one computer: another paired one must not get its secret.
        val secretFor = prefs.getString("secretFor", null) // versions before 1.2.0 didn't keep it
        val secret = if (secretFor == null || System.currentTimeMillis() > prefs.getLong("secretUntil", 0)) null else prefs.getString("secret", null)
        if (secret != null && reply[1] != secretFor) return@use
        val channel = SecureChannel(keys, Base64.decode(reply[1], Base64.NO_WRAP), nonce, Base64.decode(reply[2], Base64.NO_WRAP))

        val lines = LinkedBlockingQueue<String>()
        if (secret != null) lines.add("k $secret")
        padSize?.let(lines::add)
        lines.add("i") // from here on it also sends the ink; older versions ignore this
        val ink = InkReader()
        val pings = Pings()
        var pictures = 0
        val picture = ByteArrayOutputStream()
        val writer = thread(name = "mac-link-writer") {
            Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_DISPLAY)
            try {
                while (true) {
                    val first = lines.poll(pings.wait(), TimeUnit.MILLISECONDS)
                    val batch = mutableListOf<String>()
                    if (first != null) batch.add(first)
                    lines.drainTo(batch, 500)
                    if (pings.wait() == 0L) batch.add(pings.next()) // also shows we're alive
                    if (batch.isEmpty()) continue
                    val sealed = channel.seal(batch.joinToString("\n").toByteArray())
                    out.write(byteArrayOf((sealed.size shr 8).toByte(), sealed.size.toByte()) + sealed)
                }
            } catch (_: IOException) { s.close() } catch (_: InterruptedException) {}
        }
        try {
            while (true) {
                val sealed = ByteArray(input.readUnsignedShort()).also(input::readFully)
                val plain = channel.open(sealed)
                if (plain.isEmpty()) continue
                if (plain[0] == 1.toByte()) { // a piece of a picture: 1, 1 if it's the last, data
                    if (plain.size < 3 || picture.size() + plain.size > ScreenView.MOST) throw IOException("not a picture")
                    picture.write(plain, 2, plain.size - 2)
                    if (plain[1] == 0.toByte()) continue
                    val n = ++pictures
                    onPicture(Picture(picture.toByteArray()) { lines.add("v $n") })
                    picture.reset()
                    continue
                }
                val text = String(plain)
                ui.removeCallbacks(tooSlow)
                val state = JSONObject(text)
                if (state.has("pong")) { pings.back(state)?.let { ui.post { if (queue === lines) onDelay(it) } }; continue }
                if (state.has("ink")) { ink.read(state)?.let { ui.post { if (queue === lines) onInk(it) } }; continue }
                if (state.has("icon")) {
                    val png = Base64.decode(state.getString("png"), Base64.NO_WRAP)
                    val size = BitmapFactory.Options().apply { inJustDecodeBounds = true }
                    BitmapFactory.decodeByteArray(png, 0, png.size, size)
                    if (size.outWidth > 1024 || size.outHeight > 1024) continue
                    BitmapFactory.decodeByteArray(png, 0, png.size)?.let { ui.post { onIcon(state.getString("icon"), it) } }
                    continue
                }
                reached()
                if (state.has("error")) {
                    if (state.getString("error") == "unpaired") {
                        paired = paired - reply[1]
                        prefs.edit().remove("secret").apply()
                    } else report(me, LinkStatus.Busy)
                    return@use
                }
                val new = queue == null
                queue = lines
                if (new) {
                    prefs.edit().remove("secret").apply() // it worked, and only works once
                    ui.post { onInk(null) }
                }
                report(me, LinkStatus.Connected(state))
            }
        } finally {
            ui.removeCallbacks(tooSlow)
            if (queue === lines) queue = null
            writer.interrupt()
        }
    }

    /** Measures the round trip once a second. */
    private class Pings {
        private var id = 0 // these three: writer thread sends, reader thread answers
        private var sent = 0L
        private var due = 0L
        private val recent = ArrayDeque<Float>()
        private var ms = -1

        fun wait() = maxOf(due - SystemClock.elapsedRealtime(), 0)

        @Synchronized fun next(): String {
            due = SystemClock.elapsedRealtime() + 1000
            id = id % 9999 + 1
            sent = System.nanoTime()
            return "p $id $ms"
        }

        @Synchronized fun back(m: JSONObject): Int? {
            if (m.getInt("pong") != id) return null
            recent.addLast((System.nanoTime() - sent) / 1e6f)
            if (recent.size > 5) recent.removeFirst()
            ms = maxOf(recent.sorted()[recent.size / 2].roundToInt(), 1) // one slow packet shouldn't make it jump
            return ms
        }
    }

    private fun readLine(input: DataInputStream): String {
        val line = StringBuilder()
        while (true) {
            val c = input.read()
            if (c < 0 || line.length > 512) throw IOException("not PhonePen")
            if (c == '\n'.code) return line.toString()
            line.append(c.toChar())
        }
    }

    private fun b64(b: ByteArray) = Base64.encodeToString(b, Base64.NO_WRAP)

    private fun loadKeys(): KeyPair {
        val pub = prefs.getString("public", null)
        val priv = prefs.getString("private", null)
        if (pub != null && priv != null) return KeyFactory.getInstance("EC").run {
            KeyPair(generatePublic(X509EncodedKeySpec(Base64.decode(pub, 0))), generatePrivate(PKCS8EncodedKeySpec(Base64.decode(priv, 0))))
        }
        return KeyPairGenerator.getInstance("EC").run { initialize(ECGenParameterSpec("secp256r1")); generateKeyPair() }.also {
            prefs.edit().putString("public", b64(it.public.encoded)).putString("private", b64(it.private.encoded)).apply()
        }
    }

    private inner class Discovery : NsdManager.DiscoveryListener {
        override fun onServiceFound(info: NsdServiceInfo) = resolve(info)
        override fun onServiceLost(info: NsdServiceInfo) { wifiMac = null }
        override fun onDiscoveryStarted(type: String) {}
        override fun onDiscoveryStopped(type: String) {}
        override fun onStartDiscoveryFailed(type: String, code: Int) {}
        override fun onStopDiscoveryFailed(type: String, code: Int) {}

        @Suppress("DEPRECATION")
        private fun resolve(info: NsdServiceInfo) {
            nsd.resolveService(info, object : NsdManager.ResolveListener {
                override fun onServiceResolved(r: NsdServiceInfo) {
                    val hosts = if (Build.VERSION.SDK_INT >= 34) r.hostAddresses else listOfNotNull(r.host)
                    val host = hosts.firstOrNull { it is Inet4Address } ?: hosts.firstOrNull() ?: return
                    wifiMac = InetSocketAddress(host, r.port)
                }
                override fun onResolveFailed(i: NsdServiceInfo, code: Int) {
                    ui.postDelayed({ if (discovery === this@Discovery) resolve(info) }, 1000)
                }
            })
        }
    }
}
