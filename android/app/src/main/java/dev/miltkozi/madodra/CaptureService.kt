package dev.miltkozi.madodra

import android.app.*
import android.content.Intent
import android.content.pm.ServiceInfo
import android.content.res.Configuration as DeviceConfiguration
import android.graphics.Bitmap
import android.graphics.PixelFormat
import android.hardware.display.DisplayManager
import android.hardware.display.VirtualDisplay
import android.media.Image
import android.media.ImageReader
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.os.*
import android.view.Surface
import android.view.WindowManager
import android.widget.Toast
import java.nio.ByteBuffer
import java.util.concurrent.Executors

/** Retain an owned plane for debounce on static screens, never an ImageReader image. */
internal class Plane(val w: Int, val h: Int, val row: Int, val pixel: Int) {
    val bytes: ByteBuffer
    init {
        require(w > 0 && h > 0 && pixel >= 4 && row >= (w - 1L) * pixel + 4)
        bytes = ByteBuffer.allocateDirect(Math.multiplyExact(h, row))
    }

    fun copy(source: ByteBuffer) {
        require(source.remaining() >= (h - 1L) * row + (w - 1L) * pixel + 4)
        bytes.clear()
        bytes.put(source.slice().apply { limit(minOf(remaining(), bytes.capacity())) })
        bytes.rewind()
    }

    fun mask(r: Box) {
        val left = r.x.coerceIn(0, w)
        val end = r.right.coerceIn(left, w)
        if (end == left || r.h <= 0) return
        val fill = ByteArray((end - left - 1) * pixel + 4)
        val target = bytes.duplicate()
        for (y in r.y.coerceIn(0, h) until r.bottom.coerceIn(0, h)) {
            target.position(y * row + left * pixel)
            target.put(fill)
        }
    }

    fun bitmap(crop: Box? = null): Bitmap {
        val region = crop ?: Box(0, 0, w, h)
        val data = bytes.duplicate()
        val source = if (crop == null && pixel == 4 && row == w * 4) data else {
            val tight = ByteBuffer.allocateDirect(region.w * region.h * 4)
            for (y in region.y until region.bottom) {
                if (pixel == 4) {
                    data.limit(y * row + region.right * 4).position(y * row + region.x * 4)
                    tight.put(data)
                } else for (x in region.x until region.right) tight.putInt(data.getInt(y * row + x * pixel))
            }
            tight.flip()
        }
        val bitmap = Bitmap.createBitmap(region.w, region.h, Bitmap.Config.ARGB_8888)
        try {
            bitmap.copyPixelsFromBuffer(source)
            return bitmap
        } catch (failure: Throwable) {
            bitmap.recycle()
            throw failure
        }
    }

    fun luma() = rgbaLuma(bytes, row, pixel)

    fun stats(): String {
        var sum = 0L
        var live = 0L
        for (y in 0 until h) for (x in 0 until w) {
            val i = y * row + x * pixel
            val r = bytes[i].toInt() and 255
            val g = bytes[i + 1].toInt() and 255
            val b = bytes[i + 2].toInt() and 255
            sum += 299 * r + 587 * g + 114 * b
            if (r + g + b > 0) live++
        }
        val count = w.toDouble() * h
        val status = if (live == 0L) "검은 화면 · 보호 가능성" else "화면 신호 감지"
        return "$status · $w × $h\n평균 휘도 %.2f · 비흑색 %.2f%%".format(sum / count / 1000, live * 100 / count)
    }
}

private fun rgbaLuma(data: ByteBuffer, row: Int, pixel: Int) = Luma { x, y ->
    val i = y * row + x * pixel
    ((data[i].toInt() and 255) * 77 + (data[i + 1].toInt() and 255) * 150 +
        (data[i + 2].toInt() and 255) * 29) shr 8
}

private fun ByteBuffer.rgb(offset: Int) =
    ((get(offset).toInt() and 255) shl 16) or ((get(offset + 1).toInt() and 255) shl 8) or
        (get(offset + 2).toInt() and 255)

// A later positive match of the pill's three colored dots revokes the sampled
// result before the frame enters the core. Absence alone never enables live mode.
internal fun gripCaptured(p: Plane, grip: Box?, sw: Int, sh: Int): Boolean? {
    val area = grip?.fit(sw, sh, p.w, p.h) ?: return null
    if (area.h < 12 || area.h / 6 >= area.w / 2 ||
        area.x < 0 || area.y < 0 || area.right > p.w || area.bottom > p.h) return null
    return matchesGrip(area) { x, y ->
        p.bytes.rgb(y * p.row + x * p.pixel)
    }
}

class CaptureService : Service() {
    private val main = Handler(Looper.getMainLooper())
    private val thread = HandlerThread("projection")
    private lateinit var frames: Handler
    private val jobs = Executors.newSingleThreadExecutor()
    // Avoid queueing full-resolution bitmaps while the recognizer is busy.
    private val bitmapSlot = java.util.concurrent.Semaphore(1)
    private val power by lazy { getSystemService(PowerManager::class.java) }
    private val keyguard by lazy { getSystemService(KeyguardManager::class.java) }
    private fun canObserveMarker() = probeEnvironmentReady(power.isInteractive, keyguard.isKeyguardLocked,
        android.provider.Settings.canDrawOverlays(this))
    private val displays by lazy { getSystemService(DisplayManager::class.java) }
    private val physicalDisplay get() = displays.getDisplay(android.view.Display.DEFAULT_DISPLAY)
    private val displayListener = object : DisplayManager.DisplayListener {
        override fun onDisplayAdded(displayId: Int) = Unit
        override fun onDisplayRemoved(displayId: Int) = Unit
        override fun onDisplayChanged(displayId: Int) {
            if (displayId == android.view.Display.DEFAULT_DISPLAY) checkDisplay()
        }
    }
    private val visualContext by lazy {
        createDisplayContext(physicalDisplay).createWindowContext(WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY, null)
    }
    private val wm by lazy { visualContext.getSystemService(WindowManager::class.java) }
    private val core = MobileCore()
    private var ocr: OcrEngine? = null
    private var translator: Translator? = null
    private var projection: MediaProjection? = null
    private val status = ServiceStatus()
    private var stopping = false
    private var overlay: OverlayController? = null
    private var diagnostic = false
    private val state = CaptureState()
    private var probeDiagnostic = false
    private var announcedAuto = false
    private var displayWidth = 0
    private var displayHeight = 0
    private var scanOnScreen = false
    private var generation = CaptureGeneration()
    // Only the projection thread owns the display, reader and scratch buffer.
    private var display: VirtualDisplay? = null
    private val displayCreation = DisplayCreation()
    private var reader: ImageReader? = null
    private var plane: Plane? = null
    private var retryAfter = 0L
    private val trace = CaptureTrace { android.util.Log.d("MadodraCapture", it) }

    private val callback = object : MediaProjection.Callback() {
        override fun onStop() { stopCapture() }
        override fun onCapturedContentResize(w: Int, h: Int) {
            if (Build.VERSION.SDK_INT >= 34 && !stopping && state.resize(w, h)) restart()
        }
        override fun onCapturedContentVisibilityChanged(value: Boolean) {
            if (Build.VERSION.SDK_INT >= 34 && !stopping && state.visibilityChanged(value)) restart()
        }
    }

    override fun onBind(intent: Intent?) = null
    override fun onCreate() {
        super.onCreate()
        thread.start()
        frames = Handler(thread.looper)
        displays.registerDisplayListener(displayListener, main)
    }

    private fun foreground() {
        getSystemService(NotificationManager::class.java).createNotificationChannel(
            NotificationChannel("capture", "화면 번역", NotificationManager.IMPORTANCE_LOW))
        val stop = PendingIntent.getService(this, 0, Intent(this, CaptureService::class.java).setAction("stop"),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
        val notification = Notification.Builder(this, "capture").setSmallIcon(android.R.drawable.ic_menu_view)
            .setContentTitle("마도라 번역 모바일").setContentText("화면 공유 중 · 눌러서 중지")
            .setOngoing(true).setContentIntent(stop)
            .addAction(Notification.Action.Builder(null, "공유 중지", stop).build()).build()
        startForeground(7, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION)
    }

    @Suppress("DEPRECATION")
    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent == null || intent.action == "stop") {
            stopCapture()
            return START_NOT_STICKY
        }
        val reply = intent.getParcelableExtra<ResultReceiver>("receiver")
        if (projection != null) {
            reply?.send(0, Bundle().apply { putString("status", "기존 공유를 먼저 중지하세요") })
            return START_NOT_STICKY
        }
        status.receiver = reply
        try {
            foreground()
            val token = requireNotNull(intent.getParcelableExtra<Intent>("consent"))
            projection = requireNotNull(getSystemService(MediaProjectionManager::class.java)
                .getMediaProjection(Activity.RESULT_OK, token))
            projection?.registerCallback(callback, main)
            val bounds = wm.maximumWindowMetrics.bounds
            diagnostic = intent.getBooleanExtra("diagnostic", false)
            probeDiagnostic = diagnostic && intent.getBooleanExtra("probe", false)
            val requested = probeDiagnostic || (!diagnostic && intent.getBooleanExtra("place", true))
            state.beginSession(Build.VERSION.SDK_INT, requested, bounds.width(), bounds.height(), physicalDisplay.rotation)
            if (probeDiagnostic && state.exclusion != ExclusionState.PROBING) {
                finishWith(unknownProbe.report())
                return START_NOT_STICKY
            }
            if (probeDiagnostic) main.postDelayed({
                if (!stopping) finishWith(timeoutProbe.report())
            }, 12000)
            if (!diagnostic) {
                val settings = Settings(this)
                core.load(settings.glossary())
                translator = settings.backend(core)
                ocr = MlKitJapaneseOcrEngine()
            }
            if (!diagnostic || probeDiagnostic) {
                overlay = OverlayController(visualContext, wm) { next ->
                    if (!diagnostic && state.exclusion != ExclusionState.PROBING) {
                        if (next != state.mode) {
                            state.choose(next)
                            announcedAuto = next == Mode.AUTO
                            restart()
                        }
                    }
                }
            }
            restart()
        } catch (_: Exception) { finishWith("화면 공유 시작 실패 · 권한과 설정을 확인하세요") }
        return START_NOT_STICKY
    }

    private fun stopCapture(message: String = "화면 공유 중지됨") {
        if (stopping) return
        stopping = true
        generation.invalidate()
        status.finish(message)
        stopSelf()
    }

    private fun finishWith(message: String) {
        stopCapture(message)
        if (!diagnostic) Toast.makeText(this, message, Toast.LENGTH_LONG).show()
    }

    override fun onConfigurationChanged(newConfig: DeviceConfiguration) {
        super.onConfigurationChanged(newConfig)
        checkDisplay()
    }

    private fun checkDisplay() {
        if (projection == null || stopping) return
        // Match the overlay metrics sampled by the probe, not the selected task's size.
        val bounds = if (Build.VERSION.SDK_INT >= 34) wm.currentWindowMetrics.bounds
            else wm.maximumWindowMetrics.bounds
        if (state.configurationChanged(bounds.width(), bounds.height(), physicalDisplay.rotation)) restart()
    }

    private fun restart() {
        if (stopping) return
        generation.invalidate()
        val id = CaptureGeneration().also { generation = it }
        try {
            prepare(id)
        } catch (_: Exception) { failCapture(id) }
    }

    private fun prepare(id: CaptureGeneration) {
        val projection = projection ?: return
        val active = state.active
        val scan = active == Mode.SCAN_PENDING
        val live = state.live && (active == Mode.AUTO || active == Mode.STORY)
        val proofEpoch = state.proofEpoch
        val exclusion = state.captureBarrier(scanOnScreen)
        val (w, h) = captureSize(state.width, state.height)
        val metrics = wm.currentWindowMetrics
        val sw = metrics.bounds.width()
        val sh = metrics.bounds.height()
        val safe = metrics.safe().scale(sw, sh, w, h)
        val hybridMask = if (active == Mode.STORY && !live && !diagnostic) safe.subtitle(w, h) else null
        // Stable system bar reservations keep the controls reachable. The game itself
        // uses the immersive display, so hidden bars must not shift dialogue detection.
        val shown = metrics.windowInsets.getInsets(android.view.WindowInsets.Type.systemBars() or
            android.view.WindowInsets.Type.displayCutout())
        val story = SafeArea(shown.left, shown.top, shown.right, shown.bottom)
            .scale(sw, sh, w, h).storyInsets(w, h)
        overlay?.resize()
        overlay?.switch(active, state.live)
        if (state.exclusion == ExclusionState.PROBING) {
            startProbe(id, projection, w, h)
            return
        }
        if (announcedAuto && active == Mode.AUTO && live) {
            announcedAuto = false
            Toast.makeText(this, "실시간 자동 번역 켜짐 (스토리 + UI · 조작 버튼 유입 감시 중)", Toast.LENGTH_SHORT).show()
        }
        if ((diagnostic && !probeDiagnostic) || scan) main.postDelayed({
            if (id.active && id.current == 0L) {
                if (diagnostic) finishWith("캡처 시간 초과")
                else {
                    state.choose(Mode.UI_IDLE)
                    restart()
                    Toast.makeText(this, "화면 확인 시간 초과 · 다시 스캔하세요", Toast.LENGTH_SHORT).show()
                }
            }
        }, if (diagnostic) 14000L else 8000L)
        frames.post {
            if (!id.active) return@post
            try {
                try { display?.surface = null } finally { reader?.close() }
                reader = null
                plane = null
                retryAfter = 0
            } catch (_: Exception) { failCapture(id) }
        }

        fun connect(gripDeadline: Long = SystemClock.uptimeMillis() + 1500) {
            if (!id.active || (!scan && active != Mode.STORY && !(live && active == Mode.AUTO))) return
            // The probe hid the pill. Wait for its actual post-layout position
            // before accepting even the first live image from a new queue.
            if (live && overlay?.gripOnScreen() == null) {
                if (SystemClock.uptimeMillis() < gripDeadline) main.postDelayed({ connect(gripDeadline) }, 32)
                else revokeLive(proofEpoch)
                return
            }
            frames.postDelayed({
                if (!id.active) return@postDelayed
                try {
                    when {
                        scan -> core.configure(CoreMode.UI, safe)
                        active == Mode.AUTO -> core.configure(CoreMode.AUTO, story, aspect = 16.0 / 9.0)
                        else -> core.configure(CoreMode.STORY, story, aspect = 16.0 / 9.0, hybridMask = hybridMask)
                    }
                    val output = captureReader(w, h)
                    reader = output
                    ensureDisplay(projection, w, h).surface = output.surface
                    poll(id, active, hybridMask, sw, sh, live || exclusion.inPlace, LiveCadence(active), proofEpoch)
                } catch (_: Exception) { failCapture(id) }
            }, if (diagnostic && Build.VERSION.SDK_INT < 34) 5000L else 0L)
        }
        if (exclusion.needsBlank) {
            val windows = requireNotNull(overlay)
            var confirmed = false
            windows.clearBeforeCapture(exclusion) {
                if (!id.active) return@clearBeforeCapture
                confirmed = true
                state.blankCommitted()
                scanOnScreen = false
                if (!scan) windows.show(emptyList(), sw, sh)
                connect()
            }
            // Both a frozen scan and revoked live captions can extend beyond
            // the hybrid mask. Do not attach its reader until both clears commit.
            if (!scan) main.postDelayed({
                if (id.active && !confirmed) finishWith("오버레이 지우기 시간 초과 · 공유 중지됨")
            }, 3000)
        } else connect()
    }

    private fun captureReader(w: Int, h: Int) =
        ImageReader.newInstance(w, h, PixelFormat.RGBA_8888, 2).apply {
            // SDK 35 MediaProjection only exposes the name/size/flags overload.
            // Surface votes cannot cap the producer. Poll latest at LiveCadence,
            // without a per-vsync listener outside the short exclusion probe.
            runCatching { surface.setFrameRate(CAPTURE_HZ, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT) }
        }

    // MediaProjection tokens are single-use. Rotate/resize by replacing the surface,
    // never by asking the same projection for a second display.
    private fun ensureDisplay(projection: MediaProjection, w: Int, h: Int): VirtualDisplay {
        val dpi = resources.displayMetrics.densityDpi
        val current = display
        if (current == null) {
            try {
                display = displayCreation.create {
                    projection.createVirtualDisplay("Madodra", w, h, dpi,
                        DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, null, null, frames)
                }
            } catch (failure: Exception) {
                // Consent belongs to the session, even if the generation changed.
                main.post { if (!stopping) finishWith("화면 공유 생성 실패 · 공유를 다시 허용하세요") }
                throw failure
            }
        } else if (displayWidth != w || displayHeight != h) {
            current.resize(w, h, dpi)
        }
        displayWidth = w
        displayHeight = h
        return requireNotNull(display)
    }

    private fun fallbackToast() {
        Toast.makeText(this,
            "오버레이 제외 검사 실패 · 안전 모드(자막 + 1탭 UI)로 전환됨",
            Toast.LENGTH_LONG).show()
    }

    private fun revokeLive(epoch: Long) {
        if (stopping || !state.revoke(epoch)) return
        fallbackToast()
        restart()
    }

    private fun startProbe(id: CaptureGeneration, projection: MediaProjection, w: Int, h: Int) {
        val windows = requireNotNull(overlay)
        val settlement = state.beginProbe(SystemClock.uptimeMillis())
        val samples = ProbeFrames(settlement.deadline)
        // Every callback must still own this generation. No poll/ingest/translation is
        // scheduled until the marker has been removed and a new generation starts.
        fun finish(result: ProbeResult) {
            if (!id.active || generation !== id || stopping) return
            id.invalidate()
            val screen = wm.currentWindowMetrics.bounds
            android.util.Log.i("MadodraProbe", result.summary(w, h, screen.width(), screen.height()))
            frames.post {
                releaseAll({ display?.surface = null }, { reader?.close() })
                reader = null
            }
            if (probeDiagnostic) {
                windows.removeMarker {}
                finishWith(result.report())
                return
            }
            windows.removeMarker {
                if (generation !== id || stopping) return@removeMarker
                state.finishProbe(result)
                announcedAuto = state.active == Mode.AUTO
                scanOnScreen = false
                if (!state.live) {
                    if (result.inconclusive) Toast.makeText(this, "제외 확인 불가 · 안전 모드로 전환됨", Toast.LENGTH_LONG).show()
                    else fallbackToast()
                }
                restart()
            }
            main.postDelayed({
                if (generation === id && !stopping) finishWith("검사 마커를 지우지 못해 화면 공유를 중지했습니다")
            }, 3000)
        }
        // Observe current bounds even while waiting for a draw or a stationary game's
        // first frame. The overlay context can rotate before the service callback.
        var drawing = false
        fun checkOrientation() {
            if (!id.active || generation !== id || stopping) return
            val bounds = wm.currentWindowMetrics.bounds
            val sw = bounds.width()
            val sh = bounds.height()
            val step = settlement.sample(SystemClock.uptimeMillis(), sw, sh, w, h)
            if (step == ProbeStep.TIMEOUT) {
                finish(timeoutProbe)
                return
            }
            if (state.configurationChanged(sw, sh, physicalDisplay.rotation)) {
                restart()
                return
            }
            if (!canObserveMarker()) {
                finish(ProbeResult(ProbeReason.MARKER_HIDDEN))
                return
            }
            main.postDelayed(::checkOrientation, PROBE_POLL_MS)
            if (step != ProbeStep.READY || drawing) return
            drawing = true
            windows.probeMarker(sw, sh, { id.active }) { marker ->
                if (marker == null || !canObserveMarker()) finish(ProbeResult(ProbeReason.MARKER_HIDDEN))
                else readProbe(id, w, h, marker.fit(sw, sh, w, h)) { result, received, stamp ->
                    val current = wm.currentWindowMetrics.bounds
                    if (state.configurationChanged(current.width(), current.height(), physicalDisplay.rotation)) {
                        restart()
                    } else {
                        val reason = when {
                            SystemClock.uptimeMillis() >= settlement.deadline -> ProbeReason.TIMEOUT
                            current.width() != sw || current.height() != sh -> ProbeReason.SIZE
                            !canObserveMarker() ||
                                windows.visibleMarkerOnScreen(sw, sh) != marker -> ProbeReason.MARKER_HIDDEN
                            else -> result.reason
                        }
                        samples.accept(result.copy(reason = reason), received, stamp)?.let(::finish)
                    }
                }
            }
        }
        main.postAtTime({ finish(timeoutProbe) }, settlement.deadline)
        frames.post {
            if (!id.active) return@post
            try {
                display?.surface = null
                reader?.close()
                reader = null
                plane = null
                ensureDisplay(projection, w, h)
                main.post(::checkOrientation)
            } catch (_: Exception) {
                if (display != null) main.post { finish(unknownProbe) }
            }
        }
    }

    // A fresh queue avoids retained images from an earlier capture. Each
    // observation still needs independent main-thread visibility checks.
    private fun readProbe(id: CaptureGeneration, w: Int, h: Int, box: Box,
                          observe: (ProbeResult, Long, Long) -> Unit) {
        frames.post {
            if (!id.active) return@post
            try {
                val output = captureReader(w, h)
                reader = output
                fun acquire() {
                    if (!id.active) return
                    var stamp = 0L
                    val result = try {
                        val image = output.acquireLatestImage() ?: return
                        image.use {
                            stamp = it.timestamp
                            val p = it.planes[0]
                            val data = p.buffer.slice()
                            if (it.width != w || it.height != h || p.pixelStride < 4) ProbeResult(ProbeReason.SIZE)
                            else inspectMarker(box, w, h) { x, y ->
                                data.rgb(y * p.rowStride + x * p.pixelStride)
                            }
                        }
                    } catch (_: Exception) { unknownProbe }
                    val received = SystemClock.uptimeMillis()
                    main.post { if (id.active) observe(result, received, stamp) }
                }
                // All acquisition runs on frames. Consume an already queued image
                // immediately, then listen until a usable frame or the shared deadline.
                output.setOnImageAvailableListener({ acquire() }, frames)
                requireNotNull(display).surface = output.surface
                acquire()
            } catch (_: Exception) {
                main.post { if (id.active) observe(unknownProbe, SystemClock.uptimeMillis(), 0) }
            }
        }
    }

    private fun failCapture(id: CaptureGeneration) = main.post {
        if (id.active) finishWith("캡처 실패 · 화면 크기와 공유 상태를 확인하세요")
    }

    private fun copy(image: Image): Plane {
        val p = image.planes[0]
        val last = plane
        val out = if (last != null && last.row == p.rowStride && last.pixel == p.pixelStride) last
            else Plane(image.width, image.height, p.rowStride, p.pixelStride).also { plane = it }
        out.copy(p.buffer)
        return out
    }

    private fun poll(id: CaptureGeneration, active: Mode, hybridMask: Box?, sw: Int, sh: Int, inPlace: Boolean,
                     cadence: LiveCadence, proofEpoch: Long) {
        if (!id.active) return
        val scan = active == Mode.SCAN_PENDING
        try {
            val wait = retryAfter - SystemClock.elapsedRealtime()
            if (wait > 0) {
                frames.postDelayed({ poll(id, active, hybridMask, sw, sh, inPlace, cadence, proofEpoch) }, wait)
                return
            }
            var fresh = false
            if (!scan || plane == null) {
                reader?.acquireLatestImage()?.use { image ->
                    fresh = true
                    val p = copy(image)
                    if (inPlace && !scan) {
                        // Every fresh live frame must pass the veto before it can
                        // be retained for debounce, ingested or sent for OCR.
                        if (gripCaptured(p, overlay?.gripOnScreen(), sw, sh) != false) {
                            id.invalidate()
                            plane = null
                            main.post { revokeLive(proofEpoch) }
                            return
                        }
                    } else if (hybridMask != null) {
                        p.mask(hybridMask)
                        overlay?.pillBounds?.let { p.mask(it.fit(sw, sh, p.w, p.h)) }
                    }
                }
                if (scan && plane != null) {
                    // Only the clean copy reaches the core. Frozen comparisons use a separate reader.
                    display?.surface = null
                    reader?.close()
                    reader = null
                    main.post { if (id.active) overlay?.show(emptyList(), sw, sh) }
                }
            }
            val frame = plane
            if (frame != null && diagnostic) {
                val summary = frame.stats()
                main.post { if (id.active) finishWith(summary) }
                return
            }
            if (frame != null && cadence.shouldIngest(fresh, id.current, retryAfter != 0L)) {
                retryAfter = 0
                val decision = core.ingest(frame.bytes, frame.w, frame.h, frame.row, frame.pixel)
                val now = SystemClock.elapsedRealtime()
                cadence.observe(decision, now)
                trace.observe(decision, now)
                if (decision.clear) {
                    id.select(0)
                    if (!scan) main.post {
                        if (id.active) overlay?.show(emptyList(), frame.w, frame.h)
                    }
                }
                if (decision.ticket != 0L && id.select(decision.ticket)) {
                    val submitted = bitmapSlot.handoff({ frame.bitmap(decision.crop) }, Bitmap::recycle) { bitmap ->
                        jobs.execute { process(id, decision, scan, inPlace, bitmap, frame.w, frame.h, cadence) }
                    }
                    if (!submitted) {
                        core.reset(decision.ticket)
                        id.select(0)
                    } else if (scan) return
                }
            }
            frames.postDelayed({ poll(id, active, hybridMask, sw, sh, inPlace, cadence, proofEpoch) },
                cadence.delay(power.currentThermalStatus, SystemClock.elapsedRealtime()))
        } catch (_: Exception) { failCapture(id) }
    }

    private fun process(id: CaptureGeneration, decision: Decision, scan: Boolean, inPlace: Boolean,
                        bitmap: Bitmap, w: Int, h: Int, cadence: LiveCadence) {
        val ticket = decision.ticket
        try {
            if (!id.valid(ticket)) return
            val crop = decision.crop
            val engine = requireNotNull(ocr)
            val subtitle = crop?.let {
                val (x, y, width, height) = decision.viewport
                engine.recognizeSubtitle(bitmap, it, Box(x, y, width, height), decision.subtitlePill) { id.valid(ticket) }
            }
            val lines = subtitle?.lines ?: engine.recognize(bitmap)
            if (!id.valid(ticket)) {
                trace.result(ticket, lines.size, null, SystemClock.elapsedRealtime(), subtitle)
                return
            }
            var batch = core.submit(ticket, lines)
            val requests = batch.getJSONArray("requests")
            trace.result(ticket, lines.size, requests.length(), SystemClock.elapsedRealtime(),
                subtitle, batch.getBoolean("replace"), batch.getJSONArray("captions").length())
            if (requests.length() > 0) {
                requireNotNull(translator).translateBatch(requests, id, ticket) { answers ->
                    batch = core.complete(ticket, answers)
                }
            }
            if (batch.getBoolean("replace") || scan) {
                if (decision.ui && !scan) frames.post { if (id.valid(ticket)) cadence.published() }
                val captions = readCaptions(batch.getJSONArray("captions"), bitmap, inPlace, !decision.ui,
                    crop, w, h, decision.subtitlePill)
                main.post {
                    if (id.valid(ticket)) {
                        if (scan) {
                            state.published()
                            scanOnScreen = captions.isNotEmpty()
                        }
                        overlay?.show(captions, w, h, scan, inPlace)
                        if (scan && captions.isNotEmpty()) {
                            val screen = wm.currentWindowMetrics.bounds
                            val masks = captions.map { it.placement }
                            frames.post { watchFrozen(id, ticket, masks, screen.width(), screen.height()) }
                        }
                        if (scan && captions.isEmpty())
                            Toast.makeText(this, "인식된 UI 글자가 없습니다", Toast.LENGTH_SHORT).show()
                    }
                }
            }
        } catch (e: Exception) {
            if (e is java.util.concurrent.TimeoutException) {
                main.post { if (!stopping) finishWith("문자 인식 시간 초과 · 공유를 다시 시작하세요") }
                return
            }
            if (!id.valid(ticket)) return
            runCatching { core.reset(ticket) }
            val error = e as? TranslationError
            // Limit local OCR rechecks. FailureGate independently controls network eligibility.
            frames.post { if (id.active) retryAfter = SystemClock.elapsedRealtime() + 1000 }
            main.post {
                if (!id.active) return@post
                if (error != null && error.kind.suspends) {
                    finishWith(error.kind.description + " · 설정 확인 후 공유를 다시 시작하세요")
                } else {
                    if (scan) { state.choose(Mode.UI_IDLE); restart() }
                    if (scan || error?.suppressedRequest != true)
                        Toast.makeText(this, error?.kind?.description ?: "인식 실패 · 다시 시도합니다", Toast.LENGTH_SHORT).show()
                }
            }
        } finally {
            val slot = bitmapSlot
            val release = {
                try {
                    bitmap.recycle()
                } finally { slot.release() }
            }
            ocr?.whenIdle(release) ?: release()
        }
    }

    /** This reader can only dismiss the current result. Its pixels never enter MobileCore or OCR. */
    private fun watchFrozen(id: CaptureGeneration, ticket: Long, masks: List<Box>, sw: Int, sh: Int) {
        if (!id.valid(ticket)) return
        val source = plane ?: return
        fun dismiss() {
            main.post {
                if (id.valid(ticket) && state.clearFrozen()) restart()
            }
        }
        try {
            val watch = FrozenWatch(source.w, source.h, masks)
            val reference = source.luma()
            val monitor = captureReader(source.w, source.h)
            reader = monitor
            requireNotNull(display).surface = monitor.surface
            var lastPill: Box? = null
            fun checkFrame() {
                if (!id.valid(ticket)) return
                try {
                    monitor.acquireLatestImage()?.use { image ->
                        val pill = overlay?.pillBounds?.fit(sw, sh, source.w, source.h)
                        val excluded = if (pill == null) lastPill else lastPill?.union(pill) ?: pill
                        lastPill = pill
                        val p = image.planes[0]
                        if (watch.changed(excluded, reference, rgbaLuma(p.buffer.slice(), p.rowStride, p.pixelStride))) {
                            dismiss()
                            return
                        }
                    }
                    frames.postDelayed(::checkFrame, maxOf(450L, pollingMs(power.currentThermalStatus)))
                } catch (_: Exception) { dismiss() }
            }
            frames.postDelayed(::checkFrame, 450L)
        } catch (_: Exception) { dismiss() }
    }

    override fun onDestroy() {
        stopping = true
        generation.invalidate()
        status.finish("화면 공유 중지됨")
        releaseAll({ displays.unregisterDisplayListener(displayListener) },
            { overlay?.close() }, { projection?.unregisterCallback(callback) })
        // Queue after all earlier frame producers, then drain the bounded OCR worker.
        frames.post {
            releaseAll(
                { display?.release() }, { reader?.close() }, { plane = null }, { projection?.stop() },
                { jobs.execute { closeDrainedWorker(core, ocr) } },
                { jobs.shutdown() }, { thread.quitSafely() }
            )
        }
        try { stopForeground(STOP_FOREGROUND_REMOVE) } finally { super.onDestroy() }
    }
}
