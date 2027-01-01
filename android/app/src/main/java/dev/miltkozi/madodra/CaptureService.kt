package dev.miltkozi.madodra

import android.app.*
import android.content.Intent
import android.content.ComponentCallbacks2
import android.content.pm.ServiceInfo
import android.content.res.Configuration as DeviceConfiguration
import android.os.*
import android.widget.Toast
import java.util.concurrent.Executors

@Suppress("DEPRECATION")
internal fun shouldTrimPlamo(level: Int) = level >= ComponentCallbacks2.TRIM_MEMORY_RUNNING_LOW &&
    level != ComponentCallbacks2.TRIM_MEMORY_UI_HIDDEN

// Main-thread ownership. Display restarts reuse this session, never its startup token.
internal class CaptureStartup {
    private var current: Any? = null
    var ready = false
        private set

    fun begin() = Any().also { current = it; ready = false }
    fun stop() { current = null; ready = false }
    fun complete(token: Any, start: () -> Unit) {
        if (current !== token || ready) return
        ready = true
        start()
    }
}

class CaptureService : Service() {
    private val main = Handler(Looper.getMainLooper())
    private val thread = HandlerThread("projection")
    private lateinit var session: ProjectionSession
    private lateinit var verifier: ExclusionVerifier
    private val jobs = Executors.newSingleThreadExecutor()
    private val startup = CaptureStartup()
    // Written and closed on jobs. Main reads only after the startup handoff.
    private var pipeline: FramePipeline? = null
    private val status = ServiceStatus()
    private val state = CaptureState()
    private var stopping = false
    private var overlay: OverlayController? = null
    private var diagnostic = false
    private var probeDiagnostic = false
    private var announcedAuto = false
    private var generation = CaptureGeneration()
    private val preferences by lazy { getSharedPreferences("translation", MODE_PRIVATE) }
    private var captureConfig: Configuration? = null
    private val providerChanged = android.content.SharedPreferences.OnSharedPreferenceChangeListener { _, key ->
        if (key == "provider" || key == OnDeviceAccel.PREFERENCE) checkProvider()
    }

    private fun checkProvider() {
        val before = captureConfig ?: return
        val now = Settings(this).captureSnapshot().configuration()
        if ((before.provider == Provider.ON_DEVICE || now.provider == Provider.ON_DEVICE) && before != now)
            finishWith("번역 설정 변경 · 화면 공유를 다시 시작하세요")
    }

    override fun onBind(intent: Intent?) = null

    override fun onCreate() {
        super.onCreate()
        thread.start()
        session = ProjectionSession(this, main, Handler(thread.looper), state,
            { stopping }, ::restart, { stopCapture() }, ::finishWith)
        session.listen()
        verifier = ExclusionVerifier(this, session, state, { !stopping && generation === it },
            ::restart, ::finishWith)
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
        if (stopping || session.opened) {
            reply?.send(0, Bundle().apply { putString("status", "기존 공유를 먼저 중지하세요") })
            return START_NOT_STICKY
        }
        status.receiver = reply
        try {
            foreground()
            val token = requireNotNull(intent.getParcelableExtra<Intent>("consent"))
            session.open(token)
            diagnostic = intent.getBooleanExtra("diagnostic", false)
            probeDiagnostic = diagnostic && intent.getBooleanExtra("probe", false)
            val requested = probeDiagnostic || (!diagnostic && intent.getBooleanExtra("place", true))
            session.begin(requested)
            if (probeDiagnostic && state.exclusion != ExclusionState.PROBING) {
                finishWith(unknownProbe.report())
                return START_NOT_STICKY
            }
            if (probeDiagnostic) main.postDelayed({
                if (!stopping) finishWith(timeoutProbe.report())
            }, 12000)
            val tokenId = startup.begin()
            val settings = if (diagnostic) null else Settings(this).captureSnapshot()
            if (settings != null) {
                captureConfig = settings.configuration()
                preferences.registerOnSharedPreferenceChangeListener(providerChanged)
                checkProvider()
            }
            if (!stopping) jobs.execute { initialize(tokenId, settings) }
        } catch (_: LinkageError) {
            finishWith(NATIVE_FAILURE)
        } catch (_: Exception) { finishWith("화면 공유 시작 실패 · 권한과 설정을 확인하세요") }
        return START_NOT_STICKY
    }

    private fun initialize(token: Any, settings: Settings?) {
        val failure = try {
            val worker = FramePipeline(this, session, state, verifier, { overlay }, diagnostic,
                ::restart, ::finishWith, jobs)
            pipeline = worker
            if (settings != null) worker.initialize(settings, generation)
            null
        } catch (_: LinkageError) {
            NATIVE_FAILURE
        } catch (e: TranslationError) {
            e.kind.description
        } catch (_: Exception) {
            "화면 공유 시작 실패 · 권한과 설정을 확인하세요"
        }
        main.post {
            startup.complete(token) {
                if (failure != null) finishWith(failure) else startFrames()
            }
        }
    }

    private fun startFrames() {
        try {
            if (!diagnostic || probeDiagnostic) {
                overlay = OverlayController(session.visualContext, session.wm) { next ->
                    if (!diagnostic && state.exclusion != ExclusionState.PROBING) {
                        state.onModeTap(next) {
                            announcedAuto = next == Mode.AUTO
                            restart()
                        }?.let { Toast.makeText(this, it, Toast.LENGTH_SHORT).show() }
                    }
                }
            }
            restart()
        } catch (_: Exception) { finishWith("화면 공유 시작 실패 · 권한과 설정을 확인하세요") }
    }

    private fun stopCapture(message: String = "화면 공유 중지됨") {
        if (stopping) return
        stopping = true
        startup.stop()
        generation.invalidate()
        status.finish(message)
        stopSelf()
    }

    private fun finishWith(message: String) {
        if (stopping) return
        stopCapture(message)
        if (!diagnostic) Toast.makeText(this, message, Toast.LENGTH_LONG).show()
    }

    override fun onConfigurationChanged(newConfig: DeviceConfiguration) {
        super.onConfigurationChanged(newConfig)
        session.checkDisplay()
    }

    private fun restart() {
        if (!startup.ready || stopping) return
        generation.invalidate()
        val id = CaptureGeneration().also { generation = it }
        try {
            prepare(id)
        } catch (_: Exception) { session.failCapture(id) }
    }

    private fun prepare(id: CaptureGeneration) {
        if (!session.opened) return
        val active = state.active
        val scan = active == Mode.SCAN_PENDING
        val (w, h) = captureSize(state.width, state.height)
        overlay?.resize(state.width, state.height)
        overlay?.switch(active, state.live)
        if (state.exclusion == ExclusionState.PROBING) {
            verifier.startProbe(id, requireNotNull(overlay), w, h, probeDiagnostic) {
                announcedAuto = state.active == Mode.AUTO
                pipeline?.probeCleared()
                restart()
            }
            return
        }
        if (announcedAuto && active == Mode.AUTO && state.live) {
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
        requireNotNull(pipeline).start(id, w, h)
    }

    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        if (stopping || captureConfig?.provider != Provider.ON_DEVICE || !shouldTrimPlamo(level)) return
        val id = generation
        id.trimLocal()
        jobs.execute {
            try { pipeline?.trim() } finally { id.resumeLocal() }
        }
    }

    override fun onDestroy() {
        preferences.unregisterOnSharedPreferenceChangeListener(providerChanged)
        stopping = true
        startup.stop()
        generation.invalidate()
        status.finish("화면 공유 중지됨")
        session.unregister { overlay?.close() }
        // Every frame producer precedes this post. Drain already submitted
        // jobs before closing the recognizer and native core on their worker.
        session.frames.post {
            try {
                session.closeDisplay()
            } finally {
                jobs.drainWorker({ thread.quitSafely() }) { pipeline?.close() }
            }
        }
        try { stopForeground(STOP_FOREGROUND_REMOVE) } finally { super.onDestroy() }
    }
}
