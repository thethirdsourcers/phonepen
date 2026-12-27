package com.phonepen

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.util.Base64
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
class MacLink(context: Context, private val onStatus: (LinkStatus) -> Unit, private val onIcon: (id: String, icon: Bitmap) -> Unit) {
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

    fun send(line: String) { queue?.add(line) }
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
        prefs.edit().putString("secret", f[2]).putString("addresses", f[3]).apply()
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
        onStatus(s)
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
        val input = DataInputStream(s.getInputStream().buffered())
        val out = DataOutputStream(s.getOutputStream())

        val nonce = ByteArray(16).also { SecureRandom().nextBytes(it) }
        out.write("PP2 ${b64(SecureChannel.point(keys))} ${b64(nonce)} ${b64(Build.MODEL.toByteArray())}\n".toByteArray())
        val reply = readLine(input).split(" ")
        if (reply.size != 4 || reply[0] != "PP2") throw IOException("not PhonePen")
        if (reply[1] !in paired) return@use // someone else's Mac
        val channel = SecureChannel(keys, Base64.decode(reply[1], Base64.NO_WRAP), nonce, Base64.decode(reply[2], Base64.NO_WRAP))

        val lines = LinkedBlockingQueue<String>()
        prefs.getString("secret", null)?.let { lines.add("k $it") }
        padSize?.let(lines::add)
        val writer = thread(name = "mac-link-writer") {
            try {
                while (true) {
                    val batch = mutableListOf(lines.poll(1, TimeUnit.SECONDS) ?: "") // an empty one shows we're alive
                    lines.drainTo(batch, 500)
                    val sealed = channel.seal(batch.joinToString("\n").toByteArray())
                    out.write(byteArrayOf((sealed.size shr 8).toByte(), sealed.size.toByte()) + sealed)
                }
            } catch (_: IOException) { s.close() } catch (_: InterruptedException) {}
        }
        try {
            while (true) {
                val sealed = ByteArray(input.readUnsignedShort()).also(input::readFully)
                val text = String(channel.open(sealed))
                if (text.isEmpty()) continue
                val state = JSONObject(text)
                if (state.has("icon")) {
                    val png = Base64.decode(state.getString("png"), Base64.NO_WRAP)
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
                if (queue == null) prefs.edit().remove("secret").apply() // it worked, and only works once
                queue = lines
                report(me, LinkStatus.Connected(state))
            }
        } finally {
            queue = null
            writer.interrupt()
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
