package dev.miltkozi.madodra

import android.annotation.SuppressLint
import android.content.Context
import android.content.Intent
import android.graphics.*
import android.graphics.drawable.GradientDrawable
import android.os.SystemClock
import android.text.TextUtils
import android.view.*
import android.view.WindowManager.LayoutParams
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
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
    private val controlsSafe get() = layer.captureArea?.commonInsets(layer.safe) ?: layer.safe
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
        val (left, top) = controlsSafe.clamp(x, y, pill.width, pill.height, screen.width(), screen.height())
        if (params.x != left || params.y != top) {
            params.x = left
            params.y = top
            wm.updateViewLayout(pillWindow, params)
        }
    }

    fun resize(taskW: Int = 0, taskH: Int = 0) {
        val metrics = wm.currentWindowMetrics
        layer.safe = metrics.safe()
        screen = metrics.bounds
        val area = if (taskW > 0 && taskH > 0)
            CaptureArea(screen.width(), screen.height(), taskW, taskH) else null
        if (area != layer.captureArea) positions.clear()
        layer.captureArea = area
        val anchor = controlsSafe.clamp(anchorX, anchorY, context.dp(GRIP_TOUCH_DP), context.dp(GRIP_TOUCH_DP),
            screen.width(), screen.height())
        anchorX = anchor.first
        anchorY = anchor.second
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
            val target = markerBox(sw, sh, controlsSafe)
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
