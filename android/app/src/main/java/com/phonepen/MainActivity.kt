package com.phonepen

import android.Manifest
import android.app.Activity
import android.content.pm.ActivityInfo
import android.content.pm.PackageManager
import android.content.res.ColorStateList
import android.graphics.Bitmap
import android.graphics.Color
import android.graphics.drawable.BitmapDrawable
import android.graphics.drawable.Drawable
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.LayerDrawable
import android.graphics.drawable.RippleDrawable
import android.os.Bundle
import android.os.SystemClock
import android.text.TextUtils
import android.view.Gravity
import android.view.KeyEvent
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.widget.Button
import android.widget.FrameLayout
import android.widget.GridLayout
import android.widget.ImageButton
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.SeekBar
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import org.json.JSONObject

private const val FILL = LinearLayout.LayoutParams.MATCH_PARENT
private const val WRAP = LinearLayout.LayoutParams.WRAP_CONTENT
private const val ACCENT = 0xFF5A9EFF.toInt()

class MainActivity : Activity() {
    private lateinit var link: MacLink
    private lateinit var pad: PadView
    private lateinit var screen: ScreenView
    private lateinit var eye: ImageButton // shows the computer's screen under the ink
    private lateinit var rails: List<LinearLayout>
    private lateinit var message: LinearLayout
    private lateinit var title: TextView
    private lateinit var body: TextView
    private lateinit var scan: Button
    private lateinit var picker: LinearLayout
    private lateinit var guide: View
    private lateinit var sizePanel: LinearLayout
    private lateinit var slider: SeekBar
    private lateinit var preview: StrokePreview
    private lateinit var signal: SignalView
    private lateinit var updates: Updates
    private lateinit var updateBar: LinearLayout
    private lateinit var updateText: TextView
    private lateinit var versionText: TextView
    private var pickerMode: String? = null // "screen" or "mouse" while the picker is open
    private var state: JSONObject? = null
    private val appIcons = mutableMapOf<String, Bitmap>()
    private var inkTool = "pen" // what the pen button goes back to from the eraser
    private var used = 0L // when the pen or a finger last did something, in uptime milliseconds
    private var lastScreen = "" // where Draw on Screen was last used

    private lateinit var tools: Map<String, ImageButton>
    private lateinit var colors: List<ImageButton>
    private lateinit var colorPanel: FrameLayout
    private lateinit var colorView: ColorView
    private lateinit var size: ImageButton
    private lateinit var modes: Map<String, ImageButton>
    private lateinit var actions: Map<String, ImageButton>

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        link = MacLink(this, ::show, ::showIcon, onInk = { pad.show(it); if (it == null) screen.restart() }, onDelay = ::showDelay, onPicture = { screen.show(it) })
        screen = ScreenView(this, onReady = { link.send("v 0") }, onFail = { toast("This phone can't show the computer's screen.") })
        screen.visibility = View.GONE
        updates = Updates(this)

        tools = mapOf(
            "pen" to icon(R.drawable.ic_pen, "Pen", "tool pen"),
            "highlighter" to icon(R.drawable.ic_highlighter, "Highlighter", "tool highlighter"),
            "eraser" to icon(R.drawable.ic_eraser, "Eraser", "tool eraser"),
        )
        colors = List(5) { i ->
            if (i < 4) icon(0, "Colour ${i + 1}", "color $i")
            else icon(0, "Any colour", "color 4") { val open = colorPanel.visibility == View.VISIBLE; closePanels(); if (!open) colorPanel.visibility = View.VISIBLE }
        }
        colorView = ColorView(this) { link.send("c rgb %06X".format(it)) }
        colorPanel = FrameLayout(this).apply {
            isClickable = true
            background = round(Color.rgb(28, 28, 30), dp(16).toFloat())
            setPadding(dp(14), dp(14), dp(14), dp(14))
            visibility = View.GONE
            addView(colorView)
        }
        size = icon(0, "Thickness", null) { val open = sizePanel.visibility == View.VISIBLE; closePanels(); if (!open) sizePanel.visibility = View.VISIBLE }
        modes = mapOf(
            "page" to icon(R.drawable.ic_page, "Notes", "mode page") { closePanels() },
            "screen" to icon(R.drawable.ic_screen, "Draw on screen", null) { togglePicker("screen") },
            "mouse" to icon(R.drawable.ic_mouse, "Mouse", null) { togglePicker("mouse") },
        )
        actions = mapOf(
            "undo" to icon(R.drawable.ic_undo, "Undo", "undo"),
            "redo" to icon(R.drawable.ic_redo, "Redo", "redo"),
            "clear" to icon(R.drawable.ic_clear, "Clear", "clear"),
            "prev" to icon(R.drawable.ic_prev, "Previous page", "prev"),
            "next" to icon(R.drawable.ic_next, "Next or new page", "next"),
        )
        eye = icon(R.drawable.ic_show, "Show the computer's screen here", null) {
            link.send("c show ${if (state?.optString("show") == "on") "off" else "on"}")
            if (state?.optString("show") == "ask") sayAllow()
        }
        val info = icon(R.drawable.ic_info, "How to use the pen", null) { val open = guide.visibility == View.VISIBLE; closePanels(); if (!open) guide.visibility = View.VISIBLE }
        rails = listOf(rail(tools.values + size + colors), rail(modes.values + actions.values + eye + info))
        (eye.layoutParams as LinearLayout.LayoutParams).weight = 2f // stands in for the two page buttons

        pad = PadView(this).apply {
            onPage = { r -> screen.layoutParams = FrameLayout.LayoutParams(r.width(), r.height()).apply { leftMargin = r.left; topMargin = r.top } }
            send = link::send
            onSize = link::setPadSize
            onPen = { down ->
                if (down) { sizePanel.visibility = View.GONE; colorPanel.visibility = View.GONE }
                // the buttons step back while you write
                for (r in rails) r.animate().alpha(if (down) 0.25f else 1f).setStartDelay(if (down) 0 else 700).setDuration(200).start()
            }
        }

        title = TextView(this).apply { textSize = 20f; setTextColor(Color.WHITE); gravity = Gravity.CENTER }
        body = TextView(this).apply { textSize = 15f; setTextColor(Color.LTGRAY); gravity = Gravity.CENTER; setPadding(0, dp(10), 0, dp(20)) }
        scan = pill("Scan QR Code") { startScan() }
        picker = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            isClickable = true
            setBackgroundColor(Color.BLACK)
            setPadding(dp(24), dp(20), dp(24), 0)
            visibility = View.GONE
        }
        signal = SignalView(this)
        sizePanel = makeSizePanel()
        guide = makeGuide()
        updateBar = makeUpdateBar()
        message = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            isClickable = true
            setBackgroundColor(Color.BLACK)
            addView(title)
            addView(body)
            addView(scan, LinearLayout.LayoutParams(WRAP, dp(48)))
        }

        setContentView(LinearLayout(this).apply {
            setBackgroundColor(Color.BLACK)
            addView(rails[0], LinearLayout.LayoutParams(dp(56), FILL))
            addView(FrameLayout(context).apply {
                addView(screen, FrameLayout.LayoutParams(0, 0))
                addView(pad)
                addView(signal, FrameLayout.LayoutParams(dp(110), dp(24)).apply { setMargins(dp(16), dp(12), 0, 0) })
                addView(sizePanel, FrameLayout.LayoutParams(dp(300), FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.CENTER_VERTICAL or Gravity.START).apply { marginStart = dp(12) })
                addView(colorPanel, FrameLayout.LayoutParams(dp(300), dp(260), Gravity.CENTER_VERTICAL or Gravity.START).apply { marginStart = dp(12) })
                addView(picker)
                addView(guide)
                addView(message)
                addView(updateBar, FrameLayout.LayoutParams(WRAP, dp(48), Gravity.TOP or Gravity.CENTER_HORIZONTAL).apply { topMargin = dp(10) })
            }, LinearLayout.LayoutParams(0, FILL, 1f))
            addView(rails[1], LinearLayout.LayoutParams(dp(56), FILL))
            setOnApplyWindowInsetsListener { v, insets ->
                val i = insets.getInsets(WindowInsets.Type.displayCutout())
                v.setPadding(i.left, i.top, i.right, i.bottom)
                insets
            }
        })
        window.insetsController?.apply {
            systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            hide(WindowInsets.Type.systemBars())
        }
    }

    override fun onStart() { super.onStart(); link.start(); showUpdate(); updates.checkDaily(::showUpdate) }
    override fun onStop() { link.stop(); super.onStop() }
    override fun onDestroy() { screen.close(); super.onDestroy() }

    /** S Pen button and flicks in the air, see res/xml/air_actions.xml. */
    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        val s = state
        if (keyCode !in KeyEvent.KEYCODE_F1..KeyEvent.KEYCODE_F7 || s == null) return super.onKeyDown(keyCode, event)
        // Near the screen the button already erases or right-clicks: don't also act on it here.
        if (event.repeatCount > 0 || SystemClock.uptimeMillis() - pad.lastPen < 700) return true
        link.send("c " + when (keyCode) {
            KeyEvent.KEYCODE_F1 -> "tool " + if (s.getString("tool") == "eraser") inkTool else "eraser"
            KeyEvent.KEYCODE_F2 -> "undo"
            KeyEvent.KEYCODE_F3 -> "prev"
            KeyEvent.KEYCODE_F4 -> "next"
            KeyEvent.KEYCODE_F5 -> "color ${(s.getInt("color") + 1) % s.getJSONArray("colors").length()}"
            KeyEvent.KEYCODE_F6 -> if (s.getString("mode") == "page") "mode screen $lastScreen" else "mode page"
            else -> "clear"
        })
        return true
    }

    // Connection

    private fun show(s: LinkStatus) {
        val on = s is LinkStatus.Connected
        for (r in rails) r.visibility = if (on) View.VISIBLE else View.INVISIBLE
        if (s is LinkStatus.Connected) { stopScan(); render(s.state); showGuideOnce() } else closePanels()
        message.visibility = if (on) View.GONE else View.VISIBLE
        if (on) used = SystemClock.uptimeMillis() else { signal.ms = 0; pad.keepScreenOn = false; screen.visibility = View.GONE }
        message.removeCallbacks(turnUpright)
        if (on) requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
        else message.postDelayed(turnUpright, if (s is LinkStatus.Unpaired) 0 else 2000) // finding the computer again is quick: don't turn back and forth
        if (message.findViewById<View>(R.id.scanner) != null) return // keep scanning
        when (s) {
            is LinkStatus.Unpaired -> say("Pair with your computer", "Open PhonePen on the computer and scan the code it shows.\nBoth must be on the same Wi-Fi.")
            is LinkStatus.Searching -> say("Looking for your computer", "Open PhonePen on the computer, on the same Wi-Fi.")
            is LinkStatus.Busy -> say("Another phone is connected", "Close PhonePen on the other phone.")
            is LinkStatus.Connected -> {}
        }
    }

    override fun onUserInteraction() { used = SystemClock.uptimeMillis() }

    private fun showDelay(ms: Int) {
        signal.ms = ms
        // The screen takes the most battery: it may go off once nobody has written for a while.
        pad.keepScreenOn = SystemClock.uptimeMillis() - used < 10 * 60_000
    }

    /** Sideways only to write: the page has the computer's shape. */
    private val turnUpright = Runnable { requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_PORTRAIT }

    private fun toast(t: String) { Toast.makeText(this, t, Toast.LENGTH_LONG).show() }
    private fun sayAllow() = toast("On your computer, allow PhonePen to record the screen. Then tap the eye again.")

    private fun say(t: String, b: String) { title.text = t; body.text = b }

    private fun startScan() {
        if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
            return requestPermissions(arrayOf(Manifest.permission.CAMERA), 1)
        }
        if (message.findViewById<View>(R.id.scanner) != null) return stopScan()
        say("Point at the code on your computer", "")
        body.visibility = View.GONE
        scan.text = "Cancel"
        val view = ScannerView(this, onText = { text ->
            if (message.findViewById<View>(R.id.scanner) == null) return@ScannerView // a late frame
            if (link.pair(text)) { stopScan(); say("Connecting…", "") } else title.text = "That isn't PhonePen's code"
        }, onError = { stopScan(); say("The camera didn't start", "Close other apps that use the camera and try again.") })
        view.id = R.id.scanner
        view.keepScreenOn = true
        message.addView(view, 1, LinearLayout.LayoutParams(WRAP, WRAP).apply { setMargins(0, dp(12), 0, dp(12)) })
    }

    private fun stopScan() {
        message.findViewById<View>(R.id.scanner)?.let(message::removeView)
        body.visibility = View.VISIBLE
        scan.text = "Scan QR Code"
    }

    override fun onRequestPermissionsResult(code: Int, permissions: Array<String>, results: IntArray) {
        if (results.firstOrNull() == PackageManager.PERMISSION_GRANTED) startScan()
        else say("PhonePen needs the camera", "Only to scan your computer's code. Allow it in Settings > Apps > PhonePen > Permissions.")
    }

    // Choosing what to draw on

    private fun togglePicker(mode: String) {
        val open = pickerMode == mode
        closePanels()
        if (open) return
        pickerMode = mode
        link.send("c targets") // the list may be old
        fillPicker()
    }

    private fun closePanels() {
        pickerMode = null
        for (v in listOf(picker, sizePanel, colorPanel, guide)) v.visibility = View.GONE
    }

    private fun fillPicker() {
        val mode = pickerMode ?: return
        val s = state ?: return
        picker.removeAllViews()
        picker.addView(TextView(this).apply {
            text = if (mode == "screen") "Draw on" else "Move the mouse on"
            textSize = 18f
            gravity = Gravity.CENTER
            setTextColor(Color.WHITE)
        })
        val grid = GridLayout(this).apply { columnCount = 3 }
        val all = s.getJSONArray("targets").let { a -> List(a.length()) { a.getJSONObject(it) } }
        val firstApp = all.firstOrNull { it.getBoolean("app") }
        for (t in all.sortedBy { it.getBoolean("app") }) {
            val id = t.getString("id")
            val on = s.getString("mode") == mode && s.getString("target") == id
            grid.addView(Button(this).apply {
                tag = id
                text = t.getString("name")
                gravity = Gravity.CENTER_VERTICAL or Gravity.START
                setPadding(dp(14), 0, dp(10), 0)
                compoundDrawablePadding = dp(12)
                setIcon(this, if (t.getBoolean("app")) appIcons[id]?.let { BitmapDrawable(resources, it) } else getDrawable(R.drawable.ic_screen))
                isAllCaps = false
                isSelected = on
                maxLines = 2
                ellipsize = TextUtils.TruncateAt.END
                textSize = 15f
                setTextColor(if (on) ACCENT else Color.WHITE)
                val fill = round(if (t.getBoolean("app")) Color.rgb(28, 28, 31) else Color.rgb(28, 38, 54), dp(16).toFloat())
                if (on) fill.setStroke(dp(2), ACCENT)
                background = RippleDrawable(ColorStateList.valueOf(Color.DKGRAY), fill, null)
                stateListAnimator = null
                setOnClickListener { link.send("c mode $mode $id"); closePanels() }
            }, GridLayout.LayoutParams().apply {
                width = dp(200)
                height = dp(64)
                setMargins(dp(6), dp(6), dp(6), dp(6))
                rowSpec = GridLayout.spec(GridLayout.UNDEFINED, GridLayout.TOP) // by default boxes line up by their text
                if (t === firstApp) columnSpec = GridLayout.spec(0) // apps start on a new row
            })
        }
        picker.addView(ScrollView(this).apply { addView(grid) }, LinearLayout.LayoutParams(WRAP, 0, 1f).apply { topMargin = dp(10) })
        picker.visibility = View.VISIBLE
    }

    private fun setIcon(b: Button, icon: Drawable?) {
        icon?.setBounds(0, 0, dp(32), dp(32))
        b.setCompoundDrawablesRelative(icon, null, null, null)
    }

    /** Icons arrive one by one after the list. */
    private fun showIcon(id: String, icon: Bitmap) {
        appIcons[id] = icon
        picker.findViewWithTag<Button>(id)?.let { setIcon(it, BitmapDrawable(resources, icon)) }
    }

    // Thickness and guide

    private fun makeSizePanel(): LinearLayout {
        preview = StrokePreview(this)
        slider = SeekBar(this).apply {
            max = 10
            contentDescription = "Thickness"
            thumbTintList = ColorStateList.valueOf(ACCENT)
            progressTintList = ColorStateList.valueOf(ACCENT)
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(b: SeekBar, value: Int, byUser: Boolean) { if (byUser) link.send("c size $value") }
                override fun onStartTrackingTouch(b: SeekBar) {}
                override fun onStopTrackingTouch(b: SeekBar) {}
            })
        }
        fun step(label: String, name: String, by: Int) = Button(this).apply {
            text = label
            contentDescription = name
            textSize = 22f
            setTextColor(Color.WHITE)
            background = RippleDrawable(ColorStateList.valueOf(Color.DKGRAY), round(Color.rgb(50, 50, 55), dp(14).toFloat()), null)
            stateListAnimator = null
            setPadding(0, 0, 0, 0)
            setOnClickListener { link.send("c size ${(slider.progress + by).coerceIn(0, 10)}") }
        }
        return LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            isClickable = true
            background = round(Color.rgb(28, 28, 31), dp(20).toFloat())
            setPadding(dp(16), dp(14), dp(16), dp(14))
            visibility = View.GONE
            addView(TextView(context).apply { text = "Thickness"; textSize = 16f; setTextColor(Color.WHITE) })
            addView(FrameLayout(context).apply {
                background = round(Color.WHITE, dp(12).toFloat())
                clipToOutline = true
                addView(preview)
            }, LinearLayout.LayoutParams(FILL, dp(90)).apply { setMargins(0, dp(10), 0, dp(12)) })
            addView(LinearLayout(context).apply {
                gravity = Gravity.CENTER_VERTICAL
                addView(step("\u2212", "Thinner", -1), LinearLayout.LayoutParams(dp(48), dp(48)))
                addView(slider, LinearLayout.LayoutParams(0, dp(48), 1f))
                addView(step("+", "Thicker", 1), LinearLayout.LayoutParams(dp(48), dp(48)))
            })
        }
    }

    private fun makeGuide(): View {
        fun column(title: String, vararg rows: Triple<Int, String, String>) = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(10), 0, dp(10), 0)
            addView(TextView(context).apply { text = title; textSize = 17f; setTextColor(ACCENT); setPadding(0, 0, 0, dp(6)) })
            for ((image, name, does) in rows) addView(LinearLayout(context).apply {
                gravity = Gravity.CENTER_VERTICAL
                setPadding(0, dp(3), 0, dp(3))
                if (image != 0) addView(ImageView(context).apply { setImageResource(image) }, LinearLayout.LayoutParams(dp(24), dp(24)).apply { marginEnd = dp(12) })
                addView(LinearLayout(context).apply {
                    orientation = LinearLayout.VERTICAL
                    addView(TextView(context).apply { text = name; textSize = 14f; setTextColor(Color.WHITE) })
                    addView(TextView(context).apply { text = does; textSize = 13f; setTextColor(Color.LTGRAY) })
                }, LinearLayout.LayoutParams(0, WRAP, 1f))
            })
        }
        val columns = listOf(
            column("Pen on the screen",
                Triple(0, "Write", "Your ink shows here and on the computer. Fingers and palm are ignored."),
                Triple(0, "Hold it just above", "A dot on the computer shows where the pen is."),
                Triple(0, "Hold the pen button and write", "Erases. In Mouse mode it right-clicks."),
                Triple(0, "Tap the buttons with the pen", "Fingers don't work while the pen is close."),
                Triple(0, "Private", "What you write never leaves your own network. phonepen.thethirdsourcers.com/privacy")),
            column("Pen in the air",
                Triple(0, "Turn this on once", "Settings > Advanced features > S Pen > Air actions > App actions > PhonePen"),
                Triple(0, "Press the button", "Pen or eraser"),
                Triple(0, "Press twice", "Undo"),
                Triple(0, "Hold and flick left or right", "Previous or next page"),
                Triple(0, "Hold and flick up", "Next colour"),
                Triple(0, "Hold and flick down", "Notes or draw on screen"),
                Triple(0, "Hold and draw a circle", "Clear the page")),
            column("Buttons",
                Triple(R.drawable.ic_pen, "Pen, highlighter, eraser", "The white dot sets the thickness, the rainbow one picks any colour."),
                Triple(R.drawable.ic_page, "Notes", "Write on pages. Saved on the computer."),
                Triple(R.drawable.ic_screen, "Draw on screen", "Choose a screen or an open app."),
                Triple(R.drawable.ic_show, "See the screen", "While drawing on a screen: shows it here, under your ink. Mac only, and uses more battery."),
                Triple(R.drawable.ic_mouse, "Mouse", "The pen moves the computer's mouse."),
                Triple(R.drawable.ic_undo, "Undo and redo", "Clear can be undone too."),
                Triple(R.drawable.ic_next, "Pages", "Next on the last page adds a new one.")),
        )
        return LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            isClickable = true
            setBackgroundColor(Color.BLACK)
            setPadding(dp(16), dp(10), dp(16), dp(8))
            visibility = View.GONE
            addView(ScrollView(context).apply {
                isScrollbarFadingEnabled = false // shows that there is more
                addView(LinearLayout(context).apply { for (c in columns) addView(c, LinearLayout.LayoutParams(0, WRAP, 1f)) })
            }, LinearLayout.LayoutParams(FILL, 0, 1f))
            addView(LinearLayout(context).apply {
                gravity = Gravity.CENTER_VERTICAL
                versionText = TextView(context).apply { text = "Version ${updates.installed}"; textSize = 13f; setTextColor(Color.LTGRAY) }
                addView(versionText, LinearLayout.LayoutParams(0, WRAP, 1f))
                addView(pill("Got it") { closePanels() }, LinearLayout.LayoutParams(WRAP, dp(48)))
                addView(Button(context).apply {
                    text = "Check for updates"
                    isAllCaps = false
                    setTextColor(ACCENT)
                    background = RippleDrawable(ColorStateList.valueOf(Color.DKGRAY), null, round(Color.WHITE, dp(24).toFloat()))
                    gravity = Gravity.CENTER_VERTICAL or Gravity.END
                    setOnClickListener { checkForUpdates() }
                }, LinearLayout.LayoutParams(0, dp(48), 1f))
            }, LinearLayout.LayoutParams(FILL, WRAP).apply { topMargin = dp(4) })
        }
    }

    private fun makeUpdateBar() = LinearLayout(this).apply {
        gravity = Gravity.CENTER_VERTICAL
        isClickable = true
        background = round(Color.rgb(28, 38, 54), dp(24).toFloat())
        setPadding(dp(20), 0, dp(4), 0)
        visibility = View.GONE
        fun button(label: String, color: Int, action: () -> Unit) = Button(context).apply {
            text = label
            isAllCaps = false
            setTextColor(color)
            background = RippleDrawable(ColorStateList.valueOf(Color.DKGRAY), null, round(Color.WHITE, dp(20).toFloat()))
            setOnClickListener { action() }
        }
        updateText = TextView(context).apply { textSize = 14f; setTextColor(Color.WHITE) }
        addView(updateText)
        addView(button("Get it", ACCENT) { updates.open() }, LinearLayout.LayoutParams(WRAP, dp(48)))
        addView(button("Later", Color.LTGRAY) { updates.dismiss(); showUpdate() }, LinearLayout.LayoutParams(WRAP, dp(48)))
    }

    private fun showUpdate() {
        val new = updates.available
        updateBar.visibility = if (new == null) View.GONE else View.VISIBLE
        updateText.text = "PhonePen $new is here"
    }

    private fun checkForUpdates() {
        versionText.text = "Checking…"
        updates.ask() // also shows one that was put off
        updates.check { reached ->
            versionText.text = "Version ${updates.installed}" + when {
                !reached -> ": couldn't check, is the phone online?"
                updates.available == null -> ": the newest"
                else -> ""
            }
            showUpdate()
        }
    }

    private fun showGuideOnce() {
        val prefs = getPreferences(MODE_PRIVATE)
        if (prefs.getBoolean("guideShown", false)) return
        prefs.edit().putBoolean("guideShown", true).apply()
        guide.visibility = View.VISIBLE
    }

    // Buttons

    private fun render(s: JSONObject) {
        val asked = state?.optString("show") == "ask"
        state = s
        fillPicker()
        val tool = s.getString("tool")
        val mode = s.getString("mode")
        if (tool != "eraser") inkTool = tool
        if (mode == "screen") lastScreen = s.getString("target")
        for ((name, b) in tools) select(b, name == tool)
        for ((name, b) in modes) select(b, name == mode)
        val palette = s.getJSONArray("colors")
        colors.forEachIndexed { i, b ->
            val on = tool != "eraser" && i == s.getInt("color")
            b.isSelected = on
            b.visibility = if (i < palette.length()) View.VISIBLE else View.GONE // computers before 1.2.0 have no fifth
            if (i >= palette.length()) return@forEachIndexed
            val rgb = Color.parseColor("#" + palette.getString(i))
            val full = dp(if (on) 26 else 20)
            val dot = round(rgb, 100f).apply {
                setSize(full, full)
                setStroke(dp(2), if (on) Color.WHITE else Color.rgb(90, 90, 95))
            }
            b.setImageDrawable(if (i < 4) dot else LayerDrawable(arrayOf(rainbow(full + dp(8)), dot)).apply { setLayerInset(1, dp(4), dp(4), dp(4), dp(4)) })
            if (i == 4) colorView.show(rgb)
        }
        val dot = dp(5 + 2 * s.getInt("size"))
        size.setImageDrawable(round(Color.WHITE, 100f).apply { setSize(dot, dot) })
        if (!slider.isPressed) slider.progress = s.getInt("size")
        val ink = if (tool == "eraser") Color.LTGRAY else Color.parseColor("#" + palette.getString(s.getInt("color")))
        preview.show(s.getDouble("width").toFloat(), if (tool == "highlighter") ink and 0xFFFFFF or 0x66000000 else ink)
        if (mode == "mouse") { sizePanel.visibility = View.GONE; colorPanel.visibility = View.GONE }
        val show = s.optString("show") // only the Mac app has it
        val canShow = mode == "screen" && show != ""
        eye.visibility = if (canShow) View.VISIBLE else View.GONE
        for (name in listOf("prev", "next")) actions.getValue(name).visibility = if (canShow) View.GONE else View.VISIBLE
        select(eye, show == "on")
        if (show == "ask" && !asked) sayAllow()
        pad.overScreen = canShow && show == "on"
        screen.visibility = if (pad.overScreen) View.VISIBLE else View.GONE
        signal.background = if (pad.overScreen) round(0xB0000000.toInt(), dp(8).toFloat()) else null
        for (name in listOf("undo", "redo", "prev", "next")) enable(actions.getValue(name), s.getBoolean(name))
        for (b in tools.values + colors + size + actions.getValue("clear")) enable(b, mode != "mouse")
        pad.aspect = s.getDouble("aspect").toFloat().also { require(it > 0.01f && it < 100) }
        pad.nib = if (tool == "eraser" || mode == "mouse") null
            else PadView.Nib(palette.getString(s.getInt("color")).toInt(16), tool == "highlighter", s.getDouble("width").toFloat())
    }

    private fun select(b: ImageButton, on: Boolean) {
        b.isSelected = on
        b.imageTintList = ColorStateList.valueOf(if (on) ACCENT else Color.LTGRAY)
        (b.background as RippleDrawable).getDrawable(0).alpha = if (on) 255 else 0
    }

    private fun enable(b: ImageButton, on: Boolean) { b.isEnabled = on; b.alpha = if (on) 1f else 0.3f }

    private fun rail(buttons: Collection<View>) = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(dp(4), dp(8), dp(4), dp(8))
        for (b in buttons) addView(b, LinearLayout.LayoutParams(FILL, 0, 1f).apply { setMargins(0, dp(1), 0, dp(1)) })
    }

    private fun pill(label: String, action: () -> Unit) = Button(this).apply {
        text = label
        isAllCaps = false
        setTextColor(Color.BLACK)
        background = RippleDrawable(ColorStateList.valueOf(Color.LTGRAY), round(ACCENT, dp(24).toFloat()), null)
        setPadding(dp(32), 0, dp(32), 0)
        setOnClickListener { action() }
    }

    private fun icon(image: Int, name: String, command: String?, action: () -> Unit = {}) = ImageButton(this).apply {
        if (image != 0) { setImageResource(image); imageTintList = ColorStateList.valueOf(Color.LTGRAY) }
        contentDescription = name
        tooltipText = name
        scaleType = ImageView.ScaleType.CENTER
        val fill = round(Color.rgb(28, 38, 54), dp(14).toFloat()).apply { alpha = 0 }
        background = RippleDrawable(ColorStateList.valueOf(Color.DKGRAY), fill, round(Color.WHITE, dp(14).toFloat()))
        setOnClickListener { if (command != null) link.send("c $command"); action() }
    }

    private fun rainbow(size: Int) = GradientDrawable().apply {
        shape = GradientDrawable.OVAL
        gradientType = GradientDrawable.SWEEP_GRADIENT
        colors = IntArray(7) { Color.HSVToColor(floatArrayOf(it * 60f % 360, 0.85f, 1f)) }
        setSize(size, size)
    }

    private fun round(color: Int, radius: Float) = GradientDrawable().apply { setColor(color); cornerRadius = radius }
    private fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()
}
