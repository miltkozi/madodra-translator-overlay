package dev.miltkozi.madodra

import android.annotation.SuppressLint
import android.content.Context
import android.content.Intent
import android.graphics.*
import android.graphics.drawable.GradientDrawable
import android.os.SystemClock
import android.text.Layout
import android.text.StaticLayout
import android.text.TextPaint
import android.text.TextUtils
import android.view.*
import android.view.WindowManager.LayoutParams
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import androidx.core.graphics.get
import androidx.core.graphics.withClip
import org.json.JSONArray
import java.io.Closeable
import android.view.ViewConfiguration

// Capture and touch coordinates share the physical top-left origin even in RTL.
@SuppressLint("RtlHardcoded")
fun overlayParams(w: Int, h: Int, touchable: Boolean) = LayoutParams(
    w, h, LayoutParams.TYPE_APPLICATION_OVERLAY,
    LayoutParams.FLAG_HARDWARE_ACCELERATED or LayoutParams.FLAG_NOT_FOCUSABLE or LayoutParams.FLAG_LAYOUT_IN_SCREEN or
        (if (touchable) 0 else LayoutParams.FLAG_NOT_TOUCHABLE),
    PixelFormat.TRANSLUCENT
).apply {
    gravity = Gravity.TOP or Gravity.LEFT
    layoutInDisplayCutoutMode = LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
    fitInsetsTypes = 0
    alpha = if (touchable) 1f else OVERLAY_ALPHA
}

internal data class ErasePatch(val placement: Box, val bitmap: Bitmap?)
internal data class Caption(val text: String, val placement: Box, val background: Int, val patch: Bitmap?,
                            val extensions: List<ErasePatch> = emptyList(), val leftColumn: Box? = null,
                            val ticker: Boolean = false)

private fun JSONArray.box() = Box(getInt(0), getInt(1), getInt(2), getInt(3))

internal fun readCaptions(data: JSONArray, bitmap: Bitmap, inPlace: Boolean, story: Boolean = false,
                          crop: Box? = null, width: Int = bitmap.width, height: Int = bitmap.height,
                          subtitlePill: Boolean = false, scratch: PixelScratch = PixelScratch()): List<Caption> {
    val dx = crop?.x ?: 0
    val dy = crop?.y ?: 0
    return readCaptions(data, width, height, inPlace, story, crop, { x, y ->
        bitmap[(x - dx).coerceIn(0, bitmap.width - 1), (y - dy).coerceIn(0, bitmap.height - 1)]
    }, subtitlePill, scratch) { r, background ->
        val count = r.w * r.h
        val colors = scratch.get(count)
        bitmap.getPixels(colors, 0, r.w, r.x - dx, r.y - dy, r.w, r.h)
        for (i in 0 until count) colors[i] = compensatedColor(background, colors[i])
        // The main thread owns each immutable patch after this copy.
        Bitmap.createBitmap(colors, r.w, r.h, Bitmap.Config.ARGB_8888)
    }
}

internal fun readCaptions(data: JSONArray, width: Int, height: Int, inPlace: Boolean, story: Boolean,
                          crop: Box?, pixel: (Int, Int) -> Int, subtitlePill: Boolean = false,
                          scratch: PixelScratch = PixelScratch(), battleHud: Boolean = false,
                          patchFor: (Box, Int) -> Bitmap?): List<Caption> {
    val labels = data.mapObjects { item ->
        val lines = listOf("lines", "ruby").flatMap { field ->
            val rows = item.getJSONArray(field)
            List(rows.length()) { rows.getJSONArray(it).box() }
        }
        // StorySubtitle keeps dialogue filtering, speaker context and narration.
        // Its placement is the subtitle bar. Only verified live story uses source lines.
        val original = if (story && inPlace) lines.reduceOrNull(Box::union) else null
        if (story && inPlace && original == null) return@mapObjects null
        ScanLabel(item.getJSONObject("text").getString("target"), original ?: item.getJSONArray("placement").box(),
            original ?: item.getJSONArray("erase").box(), lines, battleHud && !story)
    }.filterNotNull()
    var budget = width * height
    // A partial UI batch keeps untranslated rows in labels for scanBounds.
    return labels.filter { it.text.isNotEmpty() }.map { label ->
        if (label.ticker) return@map Caption(label.text, label.placement, TICKER_COLOR, null, ticker = true)
        if (subtitlePill && inPlace && story && crop != null) {
            // Cover even punctuation missed by OCR. At 79% window alpha
            // the minimum reproducible gray over a white stroke is 54.
            return@map Caption(label.text, crop, moviePlate, patchFor(crop, moviePlate))
        }
        val bounds = scanBounds(label, labels, width, height, scratch, pixel)
        val plate = bounds.plate
        if (plate == null || !inPlace) return@map Caption(label.text, bounds.text, Color.BLACK, null)
        fun clipped(area: Box): Box {
            if (crop == null) return area
            // Native boxes are full-frame. Clip only the erase padding at strip edges.
            val left = maxOf(area.x, crop.x)
            val top = maxOf(area.y, crop.y)
            return Box(left, top, minOf(area.right, crop.right) - left, minOf(area.bottom, crop.bottom) - top)
        }
        val r = clipped(plate)
        if (r.w <= 0 || r.h <= 0) return@map Caption("", Box(0, 0, 0, 0), Color.BLACK, null)
        val background = if (story && crop != null) moviePlate else {
            val sampled = perimeterColor(r, width, height, scratch, pixel)
            // Preserve bright UI colors, including saturated button backgrounds.
            if (story || maxOf(sampled ushr 16 and 255, sampled ushr 8 and 255, sampled and 255) < 128)
                eraseTarget(sampled) else sampled
        }
        fun patch(area: Box): Bitmap? {
            val pixels = area.w * area.h
            if (pixels > budget) return null
            budget -= pixels
            return patchFor(area, background)
        }
        return@map Caption(label.text, r, background, patch(r), bounds.extensions.mapNotNull {
            val area = clipped(it)
            if (area.w > 0 && area.h > 0) ErasePatch(area, patch(area)) else null
        }, if (story) null else label.leftColumn(labels, r))
    }
}

internal class CaptionView(context: Context) : View(context) {
    var marker: Box? = null
    var drewMarker = false
    var captions = emptyList<Caption>()
    var mode = Mode.STORY
    var inPlace = false
    private var sourceWidth = 1
    private var sourceHeight = 1
    private var transform = CaptureTransform(1, 1, 1, 1)

    fun sourceSize(w: Int, h: Int) {
        if (w == sourceWidth && h == sourceHeight) return
        sourceWidth = w
        sourceHeight = h
        if (width > 0 && height > 0) transform = CaptureTransform(width, height, w, h)
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        if (w > 0 && h > 0) transform = CaptureTransform(w, h, sourceWidth, sourceHeight)
    }

    var safe = SafeArea()
    val subtitleBar get() = safe.subtitle(width, height)
    private val ink = TextPaint(Paint.ANTI_ALIAS_FLAG or Paint.SUBPIXEL_TEXT_FLAG).apply { typeface = Typeface.DEFAULT_BOLD }
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val glyphs = Rect()
    private val target = RectF()
    private val patchPaint = Paint(Paint.FILTER_BITMAP_FLAG)

    override fun onDraw(canvas: Canvas) {
        marker?.let { box ->
            val cell = box.w / 8f
            for (y in 0..7) for (x in 0..7) {
                val l = box.x + x * cell
                val t = box.y + y * cell
                paint.color = markerColor(x, y)
                canvas.drawRect(l, t, l + cell, t + cell, paint)
            }
            drewMarker = true
            return
        }
        if (captions.isEmpty()) return
        if (width <= 0 || height <= 0) return
        fun map(box: Box) = transform.displayBox(box)
        fun plate(r: Box, color: Int, radius: Float) {
            paint.color = color
            canvas.drawRoundRect(r.x.toFloat(), r.y.toFloat(), r.right.toFloat(), r.bottom.toFloat(), radius, radius, paint)
        }
        fun write(r: Box, text: String, light: Boolean, maxSize: Float, left: Boolean = false) {
            if (r.w <= 0 || r.h <= 0) return
            ink.color = if (light) Color.WHITE else Color.BLACK
            ink.setShadowLayer(2f, 0f, 1f, if (light) Color.BLACK else Color.WHITE)
            ink.textSize = minOf(maxSize, r.h.toFloat())
            // For a single line fit actual Korean ink, not the font's ascent/descent padding.
            if ('\n' !in text) {
                ink.getTextBounds(text, 0, text.length, glyphs)
                val scale = minOf(1f, (r.w - 4).coerceAtLeast(1) / ink.measureText(text).coerceAtLeast(1f),
                    (r.h - 2).coerceAtLeast(1).toFloat() / glyphs.height().coerceAtLeast(1))
                if (scale >= .6f) {
                    ink.textSize *= scale
                    ink.getTextBounds(text, 0, text.length, glyphs)
                    canvas.withClip(r.x, r.y, r.right, r.bottom) {
                        drawText(text, if (left) r.x.toFloat() else r.x + (r.w - ink.measureText(text)) / 2f,
                            r.y + (r.h - glyphs.height()) / 2f - glyphs.top, ink)
                    }
                    return
                }
            }
            fun layout() = StaticLayout.Builder.obtain(text, 0, text.length, ink, r.w)
                .setAlignment(if (left) Layout.Alignment.ALIGN_NORMAL else Layout.Alignment.ALIGN_CENTER).setIncludePad(false)
                .setMaxLines(4).setEllipsize(TextUtils.TruncateAt.END).build()
            var lines = layout()
            while ((lines.height > r.h || lines.getEllipsisCount(lines.lineCount - 1) > 0) && ink.textSize > 8) {
                ink.textSize *= .88f
                lines = layout()
            }
            canvas.withClip(r.x, r.y, r.right, r.bottom) {
                translate(r.x.toFloat(), r.y + (r.h - lines.height) / 2f)
                lines.draw(this)
            }
        }
        if (mode == Mode.STORY && !inPlace) {
            val bar = subtitleBar
            plate(bar, 0xff10111d.toInt(), 18f)
            write(bar, captions.joinToString("  ") { it.text }, true, context.dp(21).toFloat())
            return
        }
        fun erase(p: Box, patch: Bitmap?, background: Int) {
            if (patch != null) {
                target.set(transform.displayX(p.x), transform.displayY(p.y),
                    transform.displayX(p.right), transform.displayY(p.bottom))
                canvas.drawBitmap(patch, null, target, patchPaint)
            } else if (background != Color.BLACK) plate(map(p), background, 0f)
        }
        for (c in captions) {
            if (c.ticker) {
                val r = map(c.placement)
                plate(r, c.background, r.tickerRadius())
            } else if (!inPlace) plate(map(c.placement), 0xff181629.toInt(), 6f)
            else {
                erase(c.placement, c.patch, c.background)
                for (extra in c.extensions) erase(extra.placement, extra.bitmap, c.background)
            }
        }
        for (c in captions) {
            val r = map(c.leftColumn ?: c.placement)
            write(if (c.ticker) r.tickerText() else r, c.text, c.ticker || Color.luminance(c.background) < .43f,
                context.dp(22).toFloat(), left = c.leftColumn != null)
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

internal fun CaptureState.onModeTap(next: Mode, changed: () -> Unit): String? {
    if (!visible && (next == Mode.STORY || next == Mode.SCAN_PENDING))
        return "공유 중인 앱이 화면에 없습니다"
    if (next != mode) {
        choose(next)
        changed()
    }
    return if (next == Mode.STORY) "스토리 자동 번역 대기 중" else null
}

/** All window mutations run on the main looper. Only the pill receives touches. */
internal class OverlayController(private val context: Context, private val wm: WindowManager,
                        private val change: (Mode) -> Unit) : Closeable {
    private val layer = CaptionView(context)
    private val pill = LinearLayout(context)
    private val pillWindow = FrameLayout(context).apply { addView(pill) }
    private val windows = OverlayWindows({ wm.removeViewImmediate(layer) }, { wm.removeViewImmediate(pillWindow) })
    private val controls = PillState()
    private val diameter = context.dp(GRIP_DP)
    private val expandedBackground = GradientDrawable().apply {
        cornerRadius = context.dp(20).toFloat()
        setColor(0xff272538.toInt())
    }
    private val params = overlayParams(-2, -2, true).apply { alpha = controls.alpha }
    private val timeout = Runnable {
        controls.expire(SystemClock.uptimeMillis())
        renderControls()
    }
    private var anchorX = 0
    private var anchorY = 0
    private val blanking = PillBlanking(params) { wm.updateViewLayout(pillWindow, params) }
    private var mode = Mode.STORY
    private var screen = wm.currentWindowMetrics.bounds
    private var subtitleLayout = SubtitleLayout(screen.width(), screen.height())
    private val story: TextView
    private val auto: TextView
    private var verified = false
    private val positions = PillPositions()
    private val clear: TextView
    private val scan: TextView
    private val toggle: TextView
    val pillBounds get() = positions.current?.pill
    fun controlsForFrame(timestampNs: Long = 0L, live: Boolean = false) =
        positions.forFrame(System.nanoTime() / 1_000_000L, timestampNs / 1_000_000L, live)
    fun nextLivePoll(normal: Long, refresh: () -> Unit) =
        positions.nextPoll(System.nanoTime() / 1_000_000L, normal, refresh)
    private val onPreDraw = ViewTreeObserver.OnPreDrawListener {
        // WindowManager may clamp or offset the requested window origin.
        // A move alone need not change either child's local layout bounds.
        if (pill.isShown && pill.width > 0 && pill.height > 0) {
            positions.publish(pill.screenBounds(), controls.gripBox(pill.getChildAt(0).screenBounds(), diameter),
                System.nanoTime() / 1_000_000L)
        } else positions.clear()
        true
    }

    private fun View.screenBounds() = screenBounds(width, height, ::getLocationOnScreen)

    private val onLayerPreDraw = ViewTreeObserver.OnPreDrawListener {
        subtitleLayout.preDraw(layer.screenBounds(), layer.subtitleBar)
    }

    fun watchSubtitle(sw: Int, sh: Int, refresh: () -> Unit): Box? =
        if (layer.isLayoutRequested || !layer.isLaidOut) null else subtitleLayout.watch(sw, sh, refresh)

    init {
        fun chip(caption: String, action: () -> Unit) = TextView(context).apply {
            text = caption
            setTextColor(0xffffcae5.toInt())
            textSize = 12f
            isSingleLine = true
            setPadding(context.dp(5), context.dp(8), context.dp(5), context.dp(8))
            setOnClickListener {
                collapse()
                action()
            }
            pill.addView(this)
        }
        val grip = object : View(context) {
            private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
            private var area = Box(0, 0, 0, 0)
            override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
                super.onSizeChanged(w, h, oldw, oldh)
                area = controls.gripBox(Box(0, 0, w, h), diameter)
            }
            override fun onDraw(canvas: Canvas) {
                val cx = area.x + area.w / 2f
                if (!controls.expanded) {
                    paint.color = 0xff272538.toInt()
                    canvas.drawCircle(cx, area.y + area.h / 2f, area.w / 2f, paint)
                }
                for ((index, color) in gripColors.withIndex()) {
                    paint.color = color
                    canvas.drawCircle(cx, area.y + area.h * (index + 1) / 4f, area.h / 13f, paint)
                }
            }
            override fun performClick(): Boolean {
                super.performClick()
                if (controls.expanded) collapse() else {
                    anchorX = params.x
                    anchorY = params.y
                    controls.open(SystemClock.uptimeMillis())
                    renderControls()
                }
                return true
            }
        }
        grip.contentDescription = "번역 제어 열기 · 끌어서 이동 · 길게 눌러 위치 초기화"
        grip.setOnLongClickListener {
            collapse()
            move(layer.safe.left, layer.safe.top)
            true
        }
        pill.addView(grip, context.dp(GRIP_TOUCH_DP), context.dp(GRIP_TOUCH_DP))
        auto = chip("자동") {
            if (verified) change(Mode.AUTO)
        }.apply { visibility = View.GONE; contentDescription = "스토리와 UI 자동 번역" }
        story = chip("스토리") { change(Mode.STORY) }
        scan = chip(SCAN_LABEL) { change(scanTap()) }
        clear = chip("✕") { change(if (mode == Mode.STORY) Mode.HIDDEN else Mode.UI_IDLE) }.apply {
            contentDescription = "지우기"
            visibility = View.GONE
        }
        toggle = chip("숨김") { change(if (mode == Mode.HIDDEN) Mode.STORY else Mode.HIDDEN) }
        chip("설정") {
            change(Mode.HIDDEN)
            context.startActivity(Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        }
        chip("‹") {}.contentDescription = "접기"
        renderControls()
        var dx = 0
        var dy = 0
        var dragged = false
        val slop = ViewConfiguration.get(context).scaledTouchSlop
        grip.setOnTouchListener { view, event ->
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    pill.removeCallbacks(timeout)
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
                        anchorX = params.x
                        anchorY = params.y
                    }
                }
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                    if (!dragged && event.actionMasked == MotionEvent.ACTION_UP) {
                        if (event.eventTime - event.downTime >= ViewConfiguration.getLongPressTimeout())
                            view.performLongClick()
                        else view.performClick()
                    } else if (controls.expanded) {
                        controls.open(SystemClock.uptimeMillis())
                        renderControls()
                    }
                }
            }
            true
        }
        windows.attach(
            { wm.addView(layer, overlayParams(-1, -1, false)) },
            { wm.addView(pillWindow, params) }
        ) {
            pill.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> move(params.x, params.y) }
            pillWindow.viewTreeObserver.addOnPreDrawListener(onPreDraw)
            layer.viewTreeObserver.addOnPreDrawListener(onLayerPreDraw)
            resize()
        }
    }

    private fun collapse() {
        if (!controls.expanded) return
        controls.collapse()
        renderControls()
    }

    private fun renderControls() {
        pill.removeCallbacks(timeout)
        val expanded = controls.expanded
        val grip = pill.getChildAt(0)
        pill.background = if (expanded) expandedBackground else null
        grip.layoutParams = grip.layoutParams.apply {
            width = if (expanded) diameter else context.dp(GRIP_TOUCH_DP)
            height = context.dp(if (expanded) 40 else GRIP_TOUCH_DP)
        }
        for (i in 1 until pill.childCount) pill.getChildAt(i).visibility =
            if (expanded) View.VISIBLE else View.GONE
        updateChips()
        params.alpha = controls.alpha
        if (!expanded) {
            params.x = anchorX
            params.y = anchorY
        }
        if (pill.isAttachedToWindow) wm.updateViewLayout(pillWindow, params)
        if (expanded) pill.postDelayed(timeout, (controls.until - SystemClock.uptimeMillis()).coerceAtLeast(1))
    }

    private fun move(x: Int, y: Int) {
        if (!pill.isAttachedToWindow) return
        val (left, top) = layer.safe.clamp(x, y, pill.width, pill.height, screen.width(), screen.height())
        if (params.x != left || params.y != top) {
            params.x = left
            params.y = top
            wm.updateViewLayout(pillWindow, params)
        }
    }

    fun resize() {
        val metrics = wm.currentWindowMetrics
        layer.safe = metrics.safe()
        screen = metrics.bounds
        subtitleLayout = SubtitleLayout(screen.width(), screen.height())
        move(params.x, params.y)
        layer.invalidate()
    }

    private fun updateChips() {
        pill.getChildAt(0).invalidate()
        if (!controls.expanded) return
        fun highlight(view: TextView, selected: Boolean) {
            view.isSelected = selected
            view.setTextColor(if (selected) 0xff211a38.toInt() else 0xffd9d4e5.toInt())
            view.typeface = if (selected) Typeface.DEFAULT_BOLD else Typeface.DEFAULT
            view.background = if (selected) GradientDrawable().apply {
                cornerRadius = context.dp(16).toFloat()
                setColor(0xffcfc1ff.toInt())
            } else null
        }
        auto.visibility = if (verified) View.VISIBLE else View.GONE
        scan.text = if (verified) "1회 스캔" else SCAN_LABEL
        clear.text = "지우기"
        highlight(auto, mode.chip == ActiveChip.AUTO)
        highlight(story, mode.chip == ActiveChip.STORY)
        highlight(scan, mode.chip == ActiveChip.UI)
        highlight(toggle, mode.chip == ActiveChip.HIDE)
        toggle.text = if (mode == Mode.HIDDEN) "표시" else "숨김"
        clear.visibility = View.VISIBLE
    }

    private fun blankPill(blank: Boolean) {
        if (blank) {
            collapse()
            blanking.blank()
            pill.visibility = View.INVISIBLE
            // A fully transparent window may skip pre-draw while hidden.
            // Require a fresh position when the controls return.
            positions.clear()
        } else {
            pill.visibility = View.VISIBLE
            blanking.restore()
        }
    }

    fun switch(next: Mode, live: Boolean) {
        verified = live
        layer.marker = null
        layer.drewMarker = false
        mode = next
        layer.mode = next
        layer.inPlace = false
        layer.captions = emptyList()
        layer.invalidate()
        updateChips()
        blankPill(next == Mode.SCAN_PENDING)
    }

    // A positive match is a veto only. Missing dots can never authorize live capture.
    fun gripOnScreen(): Box? = positions.current?.grip

    fun probeMarker(sw: Int, sh: Int, active: () -> Boolean, committed: (Box?) -> Unit) {
        blankPill(true)
        fun drawWhenReady() {
            if (!active()) return
            // A fresh overlay can be attached before the first layout traversal.
            if (!layer.isLaidOut || layer.width <= 0 || layer.height <= 0 ||
                (layer.width > layer.height) != (sw > sh)) {
                layer.postOnAnimation(::drawWhenReady)
                return
            }
            val target = markerBox(sw, sh, layer.safe)
            if (target == null || !layer.isShown || !layer.isHardwareAccelerated) {
                committed(null)
                return
            }
            val origin = IntArray(2)
            layer.getLocationOnScreen(origin)
            layer.drewMarker = false
            layer.marker = target.copy(x = target.x - origin[0], y = target.y - origin[1])
            layer.viewTreeObserver.registerFrameCommitCallback {
                afterPresentation(active, { action -> layer.postOnAnimation { action() } }) {
                    committed(visibleMarkerOnScreen(sw, sh))
                }
            }
            layer.invalidate()
        }
        layer.postOnAnimation(::drawWhenReady)
    }

    fun visibleMarkerOnScreen(sw: Int, sh: Int): Box? {
        val marker = layer.marker ?: return null
        val clip = Rect()
        // View alpha is independent of the window's intentional 79% opacity.
        if (!layer.drewMarker || !layer.getGlobalVisibleRect(clip) ||
            !probeViewVisible(layer.isAttachedToWindow, layer.isShown, layer.alpha,
                layer.width, layer.height, clip.width(), clip.height()) ||
            !layer.getLocalVisibleRect(clip)) return null
        val origin = IntArray(2)
        layer.getLocationOnScreen(origin)
        return marker.markerOnScreen(Box(clip.left, clip.top, clip.width(), clip.height()),
            origin[0], origin[1], sw, sh)
    }

    fun removeMarker(ready: () -> Unit) {
        val drawn = layer.marker != null
        layer.marker = null
        layer.drewMarker = false
        if (drawn && layer.isHardwareAccelerated && layer.isShown) {
            layer.viewTreeObserver.registerFrameCommitCallback { layer.postOnAnimation { ready() } }
            layer.invalidate()
        } else ready()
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
        layer.inPlace = (frozen || verified) && inPlace
        layer.sourceSize(w, h)
        layer.captions = captions
        updateChips()
        layer.invalidate()
        blankPill(false)
    }

    override fun close() {
        pill.removeCallbacks(timeout)
        releaseAll({ pillWindow.viewTreeObserver.removeOnPreDrawListener(onPreDraw) },
            { layer.viewTreeObserver.removeOnPreDrawListener(onLayerPreDraw) },
            { blanking.close() }, { windows.close() })
    }
}
