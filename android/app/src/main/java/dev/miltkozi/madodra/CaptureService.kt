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

    fun bitmap(): Bitmap {
        val bitmap = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        val data = bytes.duplicate()
        if (pixel == 4 && row == w * 4) bitmap.copyPixelsFromBuffer(data)
        else {
            val tight = ByteBuffer.allocateDirect(w * h * 4)
            for (y in 0 until h) {
                if (pixel == 4) {
                    data.limit(y * row + w * 4).position(y * row)
                    tight.put(data)
                } else for (x in 0 until w) tight.putInt(data.getInt(y * row + x * pixel))
            }
            bitmap.copyPixelsFromBuffer(tight.flip())
        }
        return bitmap
    }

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

class CaptureService : Service() {
    private val main = Handler(Looper.getMainLooper())
    private val thread = HandlerThread("projection")
    private lateinit var frames: Handler
    private val jobs = Executors.newSingleThreadExecutor()
    // Avoid queueing full-resolution bitmaps while the recognizer is busy.
    private val bitmapSlot = java.util.concurrent.Semaphore(1)
    private val power by lazy { getSystemService(PowerManager::class.java) }
    private val visualContext by lazy {
        val display = getSystemService(DisplayManager::class.java).getDisplay(android.view.Display.DEFAULT_DISPLAY)
        createDisplayContext(display).createWindowContext(WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY, null)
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
    private var preferPlacement = false
    private var scanOnScreen = false
    private var width = 0
    private var height = 0
    private var generation = CaptureGeneration()
    // Only the projection thread owns the display, reader and scratch buffer.
    private var display: VirtualDisplay? = null
    private var reader: ImageReader? = null
    private var plane: Plane? = null
    private var retryAfter = 0L

    private val callback = object : MediaProjection.Callback() {
        override fun onStop() { stopCapture() }
        override fun onCapturedContentResize(w: Int, h: Int) {
            if (Build.VERSION.SDK_INT >= 34 && w > 0 && h > 0 && (w != width || h != height)) {
                width = w
                height = h
                state.displayChanged()
                restart()
            }
        }
        override fun onCapturedContentVisibilityChanged(value: Boolean) {
            if (Build.VERSION.SDK_INT >= 34 && value != state.visible) {
                state.displayChanged(value)
                restart()
            }
        }
    }

    override fun onBind(intent: Intent?) = null
    override fun onCreate() {
        super.onCreate()
        thread.start()
        frames = Handler(thread.looper)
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
            width = bounds.width()
            height = bounds.height()
            diagnostic = intent.getBooleanExtra("diagnostic", false)
            if (!diagnostic) {
                val settings = Settings(this)
                core.load(settings.glossary())
                translator = settings.backend(core)
                ocr = MlKitJapaneseOcrEngine()
                preferPlacement = Build.VERSION.SDK_INT >= 34 && intent.getBooleanExtra("place", false)
                overlay = OverlayController(visualContext, wm) { next ->
                    state.choose(next)
                    restart()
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
        if (projection == null) return
        if (Build.VERSION.SDK_INT < 34) {
            val bounds = wm.maximumWindowMetrics.bounds
            width = bounds.width()
            height = bounds.height()
        }
        state.displayChanged()
        restart()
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
        val exclusion = OverlayExclusion(active, preferPlacement, scanOnScreen)
        val w = width
        val h = height
        val metrics = wm.currentWindowMetrics
        val sw = metrics.bounds.width()
        val sh = metrics.bounds.height()
        val safe = metrics.safe().scale(sw, sh, w, h)
        overlay?.resize()
        overlay?.switch(active)
        if (diagnostic || scan) main.postDelayed({
            if (id.active && id.current == 0L) {
                if (diagnostic) finishWith("캡처 시간 초과")
                else {
                    state.choose(Mode.STORY)
                    restart()
                    Toast.makeText(this, "화면 확인 시간 초과 · 스토리 모드로 복귀", Toast.LENGTH_SHORT).show()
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

        fun connect() {
            if (!id.active || active == Mode.HIDDEN || active == Mode.SCAN_FROZEN) return
            frames.postDelayed({
                if (!id.active) return@postDelayed
                try {
                    core.configure(scan, safe)
                    val output = ImageReader.newInstance(w, h, PixelFormat.RGBA_8888, 2)
                    reader = output
                    val dpi = resources.displayMetrics.densityDpi
                    val existing = display
                    if (existing == null) {
                        display = requireNotNull(projection.createVirtualDisplay("Madodra", w, h, dpi,
                            DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, output.surface, null, frames))
                    } else {
                        existing.resize(w, h, dpi)
                        existing.surface = output.surface
                    }
                    poll(id, active, safe, sw, sh, exclusion.inPlace)
                } catch (_: Exception) { failCapture(id) }
            }, if (diagnostic && Build.VERSION.SDK_INT < 34) 5000L else 0L)
        }
        if (exclusion.needsBlank) {
            val windows = requireNotNull(overlay)
            var confirmed = false
            windows.clearBeforeCapture(exclusion) {
                if (!id.active) return@clearBeforeCapture
                confirmed = true
                scanOnScreen = false
                if (!scan) windows.show(emptyList(), sw, sh)
                connect()
            }
            // Never resume live analysis over the outgoing frozen scan without a committed clear.
            if (!scan) main.postDelayed({
                if (id.active && !confirmed) finishWith("오버레이 지우기 시간 초과 · 공유 중지됨")
            }, 3000)
        } else connect()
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

    private fun poll(id: CaptureGeneration, active: Mode, safe: SafeArea, sw: Int, sh: Int, inPlace: Boolean) {
        if (!id.active) return
        val scan = active == Mode.SCAN_PENDING
        try {
            if (!scan || plane == null) {
                reader?.acquireLatestImage()?.use { image ->
                    val p = copy(image)
                    if (!scan && !diagnostic) {
                        p.mask(safe.subtitle(p.w, p.h))
                        overlay?.pillBounds?.let { p.mask(it.scaled(sw, sh, p.w, p.h)) }
                    }
                }
                if (scan && plane != null) {
                    // Debounce only the captured copy. Never connect an input while showing a scan.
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
            if (frame != null && SystemClock.elapsedRealtime() >= retryAfter) {
                val decision = core.ingest(frame.bytes, frame.w, frame.h, frame.row, frame.pixel)
                if (decision.clear) {
                    id.select(0)
                    if (!scan) main.post {
                        if (id.active) overlay?.show(emptyList(), frame.w, frame.h)
                    }
                }
                if (decision.ticket != 0L && id.select(decision.ticket)) {
                    if (!bitmapSlot.tryAcquire()) {
                        core.reset(decision.ticket)
                        id.select(0)
                    } else {
                        val bitmap = frame.bitmap()
                        jobs.execute { process(id, decision.ticket, scan, inPlace, bitmap) }
                        if (scan) return
                    }
                }
            }
            frames.postDelayed({ poll(id, active, safe, sw, sh, inPlace) }, pollingMs(power.currentThermalStatus))
        } catch (_: Exception) { failCapture(id) }
    }

    private fun process(id: CaptureGeneration, ticket: Long, scan: Boolean, inPlace: Boolean, bitmap: Bitmap) {
        try {
            if (!id.valid(ticket)) return
            val lines = requireNotNull(ocr).recognize(bitmap)
            if (!id.valid(ticket)) return
            var batch = core.submit(ticket, lines)
            val requests = batch.getJSONArray("requests")
            if (requests.length() > 0) {
                requireNotNull(translator).translateBatch(requests, id, ticket) { answers ->
                    batch = core.complete(ticket, answers)
                }
            }
            if (batch.getBoolean("replace") || scan) {
                val captions = readCaptions(batch.getJSONArray("captions"), bitmap, inPlace)
                val w = bitmap.width
                val h = bitmap.height
                main.post {
                    if (id.valid(ticket)) {
                        if (scan) {
                            state.published()
                            scanOnScreen = captions.isNotEmpty()
                        }
                        overlay?.show(captions, w, h, scan, inPlace)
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
                    if (scan) { state.choose(Mode.STORY); restart() }
                    if (scan || error?.suppressedRequest != true)
                        Toast.makeText(this, error?.kind?.description ?: "인식 실패 · 다시 시도합니다", Toast.LENGTH_SHORT).show()
                }
            }
        } finally {
            val slot = bitmapSlot
            val release = { try { bitmap.recycle() } finally { slot.release() } }
            ocr?.whenIdle(release) ?: release()
        }
    }

    override fun onDestroy() {
        stopping = true
        generation.invalidate()
        status.finish("화면 공유 중지됨")
        releaseAll({ overlay?.close() }, { projection?.unregisterCallback(callback) })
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
