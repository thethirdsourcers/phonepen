package com.phonepen

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Handler
import android.os.Looper
import java.io.IOException
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URL
import kotlin.concurrent.thread
import org.json.JSONException
import org.json.JSONObject

private const val SITE = "https://phonepen.thethirdsourcers.com"
private const val DAY = 24 * 60 * 60 * 1000L

/** Looks for a newer version once a day. It only tells: getting it is up to Google Play or the website. */
class Updates(private val context: Context) {
    private val prefs = context.getSharedPreferences("updates", Context.MODE_PRIVATE)
    private val fromPlay = context.packageManager.getInstallSourceInfo(context.packageName).installingPackageName == "com.android.vending"
    val installed: String = context.packageManager.getPackageInfo(context.packageName, 0).versionName ?: "0"

    /** A newer version than this one, unless it was dismissed. */
    val available get() = newest.takeIf { newer(it, installed) && it != prefs.getString("dismissed", null) }
    private val newest get() = prefs.getString("newest", null) ?: "0"

    fun dismiss() = prefs.edit().putString("dismissed", newest).apply()

    fun ask() = prefs.edit().remove("dismissed").apply()

    fun open() = context.startActivity(Intent(Intent.ACTION_VIEW,
        Uri.parse(if (fromPlay) "https://play.google.com/store/apps/details?id=${context.packageName}" else "$SITE/#download")))

    fun checkDaily(done: () -> Unit) {
        if (System.currentTimeMillis() - prefs.getLong("checked", 0) !in 0..DAY) check { done() }
    }

    /** Calls back on the UI thread, with false if the website couldn't be reached. */
    fun check(done: (Boolean) -> Unit) {
        val ui = Handler(Looper.getMainLooper())
        thread(name = "updates") {
            val found = try {
                val c = URL("$SITE/version.json").openConnection() as HttpURLConnection
                c.connectTimeout = 5000
                c.readTimeout = 5000
                c.useCaches = false
                c.setRequestProperty("User-Agent", "PhonePen") // Android's own names the phone model
                try { JSONObject(c.inputStream.use(::firstPart)).getString(if (fromPlay) "play" else "latest") } finally { c.disconnect() }
            } catch (_: IOException) { null } catch (_: JSONException) { null }
            ui.post {
                if (found != null) prefs.edit().putString("newest", found).putLong("checked", System.currentTimeMillis()).apply()
                done(found != null)
            }
        }
    }

    /** The answer is tiny; whatever else comes is cut off. */
    private fun firstPart(s: InputStream): String {
        val b = ByteArray(4096)
        var n = 0
        while (n < b.size) { val more = s.read(b, n, b.size - n); if (more < 0) break; n += more }
        return String(b, 0, n)
    }

    companion object {
        /** 1.10.0 is newer than 1.9.2. Anything that isn't a version never is. */
        fun newer(a: String, b: String): Boolean {
            val (x, y) = listOf(a, b).map { v -> v.split(".").map { it.toIntOrNull() ?: return false } }
            for (i in 0 until maxOf(x.size, y.size)) (x.getOrElse(i) { 0 } - y.getOrElse(i) { 0 }).let { if (it != 0) return it > 0 }
            return false
        }
    }
}
