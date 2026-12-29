package dev.miltkozi.madodra

import android.content.Context
import android.content.Intent
import android.graphics.*
import android.graphics.drawable.GradientDrawable
import android.text.Layout
import android.text.StaticLayout
import android.text.TextPaint
import android.text.TextUtils
import android.view.*
import android.view.WindowManager.LayoutParams
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import org.json.JSONArray
import java.io.Closeable
import android.view.ViewConfiguration

fun overlayParams(w: Int, h: Int, touchable: Boolean) = LayoutParams(
    w, h, LayoutParams.TYPE_APPLICATION_OVERLAY,
    LayoutParams.FLAG_HARDWARE_ACCELERATED or LayoutParams.FLAG_NOT_FOCUSABLE or LayoutParams.FLAG_LAYOUT_IN_SCREEN or
        (if (touchable) 0 else LayoutParams.FLAG_NOT_TOUCHABLE),
    PixelFormat.TRANSLUCENT
).apply {
    gravity = Gravity.TOP or Gravity.LEFT
    layoutInDisplayCutoutMode = LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
    fitInsetsTypes = 0
    alpha = if (touchable) 1f else 0.78f
}

internal val gripColors = intArrayOf(0xffff91c5.toInt(), 0xff7ce5e1.toInt(), 0xffc0a1ff.toInt())
data class Caption(val text: String, val placement: Box, val masks: List<Pair<Box, Int>>)

private fun JSONArray.box() = Box(getInt(0), getInt(1), getInt(2), getInt(3))

// Sample the perimeter of each line, avoiding bright glyphs inside the erase mask.
private fun Bitmap.background(r: Box): Int {
    val samples = ArrayList<Int>()
    fun sample(x: Int, y: Int) {
        samples.add(getPixel(x.coerceIn(0, width - 1), y.coerceIn(0, height - 1)))
    }
    for (x in r.x until r.right step maxOf(1, r.w / 12)) {
        sample(x, r.y - 2)
        sample(x, r.bottom + 1)
    }
    return samples.sortedBy { Color.luminance(it) }[samples.size / 2]
}

fun readCaptions(data: JSONArray, bitmap: Bitmap, inPlace: Boolean) = data.mapObjects { item ->
    val erase = item.getJSONArray("erase").box()
    val masks = mutableListOf<Pair<Box, Int>>()
    if (inPlace && erase.w > 0 && erase.h > 0) {
        for (field in listOf("lines", "ruby")) {
            val rows = item.getJSONArray(field)
            for (i in 0 until rows.length()) {
                val r = rows.getJSONArray(i).box()
                val l = maxOf(erase.x, r.x - 1)
                val t = maxOf(erase.y, r.y - 1)
                val mask = Box(l, t, minOf(erase.right, r.right + 1) - l, minOf(erase.bottom, r.bottom + 1) - t)
                if (mask.w > 0 && mask.h > 0) masks.add(mask to bitmap.background(mask))
            }
        }
        if (masks.isEmpty()) masks.add(erase to bitmap.background(erase))
    }
    Caption(item.getJSONObject("text").getString("target"), item.getJSONArray("placement").box(), masks)
}

private class CaptionView(context: Context) : View(context) {
    var captions = emptyList<Caption>()
    var mode = Mode.STORY
    var inPlace = false
    var sourceWidth = 1
    var sourceHeight = 1
    var safe = SafeArea()
    private val ink = TextPaint(Paint.ANTI_ALIAS_FLAG).apply { typeface = Typeface.DEFAULT_BOLD }
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)

    override fun onDraw(canvas: Canvas) {
        if (captions.isEmpty()) return
        fun map(box: Box) = box.scaled(sourceWidth, sourceHeight, width, height)
        fun plate(r: Box, color: Int, radius: Float) {
            paint.color = color
            canvas.drawRoundRect(r.x.toFloat(), r.y.toFloat(), r.right.toFloat(), r.bottom.toFloat(), radius, radius, paint)
        }
        fun write(r: Box, text: String, light: Boolean, maxSize: Float) {
            if (r.w <= 0 || r.h <= 0) return
            ink.color = if (light) Color.WHITE else Color.BLACK
            ink.setShadowLayer(2f, 0f, 1f, if (light) Color.BLACK else Color.WHITE)
            ink.textSize = minOf(maxSize, r.h * 0.88f)
            fun layout() = StaticLayout.Builder.obtain(text, 0, text.length, ink, r.w)
                .setAlignment(Layout.Alignment.ALIGN_CENTER).setIncludePad(false)
                .setMaxLines(4).setEllipsize(TextUtils.TruncateAt.END).build()
            var lines = layout()
            while ((lines.height > r.h || lines.getEllipsisCount(lines.lineCount - 1) > 0) && ink.textSize > 8) {
                ink.textSize *= .88f
                lines = layout()
            }
            canvas.save()
            canvas.clipRect(r.x, r.y, r.right, r.bottom)
            canvas.translate(r.x.toFloat(), r.y + (r.h - lines.height) / 2f)
            lines.draw(canvas)
            canvas.restore()
        }
        if (mode == Mode.STORY) {
            val bar = safe.subtitle(width, height)
            plate(bar, 0xff10111d.toInt(), 18f)
            write(bar, captions.joinToString("  ") { it.text }, true, context.dp(21).toFloat())
            return
        }
        for (c in captions) {
            val r = map(c.placement)
            if (!inPlace) plate(r, 0xff181629.toInt(), 6f)
            else c.masks.forEach { (box, color) -> plate(map(box), color, 0f) }
            val background = c.masks.firstOrNull()?.second ?: Color.BLACK
            write(r, c.text, Color.luminance(background) < .43f, context.dp(20).toFloat())
        }
    }
}

/** A hidden child alone leaves a touchable, obscuring overlay window. */
internal class PillBlanking(private val params: LayoutParams, private val update: () -> Unit) : Closeable {
    private var savedFlags: Int? = null
    private var savedAlpha = 1f

    fun blank() {
        if (savedFlags != null) return
        savedFlags = params.flags
        savedAlpha = params.alpha
        params.flags = params.flags or LayoutParams.FLAG_NOT_TOUCHABLE
        params.alpha = 0f
        update()
    }

    fun restore() {
        params.flags = savedFlags ?: return
        params.alpha = savedAlpha
        update()
        savedFlags = null
    }

    override fun close() = restore()
}

/** All window mutations run on the main looper. Only the pill receives touches. */
internal class OverlayController(private val context: Context, private val wm: WindowManager,
                        private val change: (Mode) -> Unit) : Closeable {
    private val layer = CaptionView(context)
    private val pill = LinearLayout(context)
    private val pillWindow = FrameLayout(context).apply { addView(pill) }
    private val windows = OverlayWindows({ wm.removeViewImmediate(layer) }, { wm.removeViewImmediate(pillWindow) })
    private val params = overlayParams(-2, -2, true)
    private val blanking = PillBlanking(params) { wm.updateViewLayout(pillWindow, params) }
    private var mode = Mode.STORY
    private var screen = wm.currentWindowMetrics.bounds
    private val scan: TextView
    private val toggle: TextView
    @Volatile var pillBounds: Box? = null
        private set

    init {
        pill.background = GradientDrawable().apply {
            cornerRadius = context.dp(20).toFloat()
            setColor(0xff272538.toInt())
        }
        fun chip(caption: String, action: () -> Unit) = TextView(context).apply {
            text = caption
            setTextColor(0xffffcae5.toInt())
            textSize = 13f
            setPadding(context.dp(7), context.dp(8), context.dp(7), context.dp(8))
            setOnClickListener { action() }
            pill.addView(this)
        }
        val grip = object : View(context) {
            private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
            override fun onDraw(canvas: Canvas) {
                for ((index, color) in gripColors.withIndex()) {
                    paint.color = color
                    canvas.drawCircle(width / 2f, height * (index + 1) / 4f, height / 12f, paint)
                }
            }
            override fun performClick(): Boolean {
                super.performClick()
                move(layer.safe.left, layer.safe.top)
                return true
            }
        }
        grip.contentDescription = "끌어서 이동 · 누르면 위치 초기화"
        pill.addView(grip, context.dp(32), -1)
        chip("스토리") { change(Mode.STORY) }
        scan = chip("UI 스캔") { change(if (scanning()) Mode.STORY else Mode.SCAN_PENDING) }
        toggle = chip("숨김") { change(if (mode == Mode.HIDDEN) Mode.STORY else Mode.HIDDEN) }
        chip("진단/설정") {
            change(Mode.HIDDEN)
            context.startActivity(Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        }
        var dx = 0
        var dy = 0
        var dragged = false
        val slop = ViewConfiguration.get(context).scaledTouchSlop
        grip.setOnTouchListener { view, event ->
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    dragged = false
                    dx = params.x - event.rawX.toInt()
                    dy = params.y - event.rawY.toInt()
                }
                MotionEvent.ACTION_MOVE -> {
                    val x = event.rawX.toInt() + dx
                    val y = event.rawY.toInt() + dy
                    if (dragged || kotlin.math.abs(params.x - x) + kotlin.math.abs(params.y - y) > slop) {
                        dragged = true
                        move(x, y)
                    }
                }
                MotionEvent.ACTION_UP -> if (!dragged) view.performClick()
            }
            true
        }
        windows.attach(
            { wm.addView(layer, overlayParams(-1, -1, false)) },
            { wm.addView(pillWindow, params) }
        ) {
            pill.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> move(params.x, params.y) }
            resize()
        }
    }

    private fun move(x: Int, y: Int) {
        if (!pill.isAttachedToWindow) return
        val (left, top) = layer.safe.clamp(x, y, pill.width, pill.height, screen.width(), screen.height())
        if (params.x != left || params.y != top) {
            params.x = left
            params.y = top
            wm.updateViewLayout(pillWindow, params)
        }
        pillBounds = Box(left, top, pill.width, pill.height)
    }

    fun resize() {
        val metrics = wm.currentWindowMetrics
        layer.safe = metrics.safe()
        screen = metrics.bounds
        move(params.x, params.y)
        layer.invalidate()
    }

    private fun scanning() = mode == Mode.SCAN_PENDING || mode == Mode.SCAN_FROZEN

    private fun blankPill(blank: Boolean) {
        if (blank) {
            blanking.blank()
            pill.visibility = View.INVISIBLE
        } else {
            pill.visibility = View.VISIBLE
            blanking.restore()
        }
    }

    fun switch(next: Mode) {
        mode = next
        layer.mode = next
        layer.inPlace = false
        layer.captions = emptyList()
        layer.invalidate()
        scan.text = if (scanning()) "닫기" else "UI 스캔"
        toggle.text = if (next == Mode.HIDDEN) "표시" else "숨김"
        blankPill(next == Mode.SCAN_PENDING)
    }

    // Keep each window root visible so that the renderer commits a blank buffer.
    // Commit callbacks are followed by another vsync before a new surface is attached.
    fun clearBeforeCapture(exclusion: OverlayExclusion, ready: () -> Unit) {
        check(exclusion.needsBlank)
        blankPill(true)
        for (view in listOf<View>(layer, pillWindow)) {
            check(view.isHardwareAccelerated)
            view.viewTreeObserver.registerFrameCommitCallback {
                if (exclusion.committed(view === layer)) {
                    view.postOnAnimation { if (exclusion.takeFrame()) ready() }
                }
            }
            view.invalidate()
        }
    }

    fun show(captions: List<Caption>, w: Int, h: Int, frozen: Boolean = false, inPlace: Boolean = false) {
        if (frozen) mode = Mode.SCAN_FROZEN
        layer.mode = mode
        layer.inPlace = frozen && inPlace
        layer.sourceWidth = w
        layer.sourceHeight = h
        layer.captions = captions
        layer.invalidate()
        blankPill(false)
    }

    override fun close() = releaseAll({ blanking.close() }, { windows.close() })
}
