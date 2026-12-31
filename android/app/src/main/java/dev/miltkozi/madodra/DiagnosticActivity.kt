package dev.miltkozi.madodra

import android.app.ActivityManager
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.os.*
import android.provider.Settings as SystemSettings
import android.view.MotionEvent
import android.view.View
import android.widget.TextView
import android.widget.Toast
import androidx.core.graphics.createBitmap
import com.google.android.material.button.MaterialButton

class DiagnosticActivity : Screen() {
    private lateinit var info: TextView
    private var testLayer: View? = null
    private lateinit var target: MaterialButton
    private var passedThrough = false
    private val timeout = Runnable { clearTest(); result.text = "시간 초과 · 다시 시도하세요" }

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        info = label("", 14f)
        val selection = restoreSelection(settings.selection, settings.recommended,
            intent.getBooleanExtra("automatic", false), intent.getStringExtra(OcrChoice.PREFERENCE),
            intent.getStringExtra(OcrAccelerator.PREFERENCE))
        val (choice, accelerator) = selection
        label(choice.title + if (choice == OcrChoice.MLKIT) "" else " · ${accelerator.name}")
        button("OCR 속도 검사 · 일본어 예문") {
            runTask({
                val stats = OcrStats()
                stats.open(applicationContext, selection) { message ->
                    runOnUiThread { Toast.makeText(applicationContext, message, Toast.LENGTH_LONG).show() }
                }.use { engine ->
                    val bitmap = createBitmap(1544, 720)
                    try {
                        bitmap.eraseColor(Color.BLACK)
                        Canvas(bitmap).drawText("彼女たちが生きた証", 460f, 560f, Paint(Paint.ANTI_ALIAS_FLAG).apply {
                            color = Color.WHITE
                            textSize = 42f
                        })
                        val lines = engine.recognize(bitmap)
                        "${stats.diagnostic()} · ${lines.size}줄"
                    } finally {
                        engine.whenIdle { bitmap.recycle() }
                    }
                }
            })
        }
        button("JNI 코어 자체 검사") {
            runTask({
                val start = SystemClock.elapsedRealtime()
                val count = runCatching { MobileCore().use { it.selfTest(MobileCore.bundled(this)) } }.getOrNull()
                val status = if (count == 1052) "PASS · 용어 $count" else "FAIL · 코어 검사"
                "$status · 루비 · PvP · 주소 · RGBA\n${SystemClock.elapsedRealtime() - start} ms"
            })
        }
        button("한 프레임 캡처 · FLAG_SECURE 확인") { capture() }
        button("단일 앱 오버레이 제외 실증 검사") {
            capture(place = true, probe = true)
        }.isEnabled = Build.VERSION.SDK_INT >= 34
        if (Build.VERSION.SDK_INT < 34) label("공유 동의 후 5초 안에 게임으로 전환한 뒤 이 화면에서 결과를 확인하세요.", 13f)
        label("검은 화면만으로 보호 여부를 확정할 수 없습니다. 먼저 진행 중인 공유를 중지하세요.", 13f)
        target = button("터치 통과 시험 시작") {}
        target.setOnClickListener {
            if (testLayer != null) {
                result.text = if (passedThrough) "PASS · 아래 버튼이 터치를 받았습니다" else "FAIL · 겹친 영역을 직접 누르세요"
                clearTest()
            } else if (!SystemSettings.canDrawOverlays(this)) result.text = "표시 권한이 필요합니다"
            else {
                val marker = View(this).apply { setBackgroundColor(Color.argb(110, 143, 125, 255)) }
                val xy = IntArray(2)
                target.getLocationOnScreen(xy)
                val params = overlayParams(target.width, target.height, false).apply { x = xy[0]; y = xy[1] }
                runCatching { windowManager.addView(marker, params) }.onSuccess {
                    testLayer = marker
                    target.text = "보라색 영역을 다시 누르세요"
                    info.postDelayed(timeout, 10000)
                }.onFailure { result.setText(R.string.overlay_permission_failed) }
            }
        }
        button("현재 번역 서버 연결 테스트") {
            runTask({ MobileCore().use { settings.backend(it).use { backend -> backend.probe() } }; "PASS · ${settings.selected.title}" })
        }
        label("Azure와 PFN PLaMo 검사는 짧은 일본어를 번역합니다.", 13f)
        button("뒤로") { finish() }
    }

    override fun onResume() {
        super.onResume()
        val metrics = windowManager.currentWindowMetrics
        val dm = resources.displayMetrics
        val ram = ActivityManager.MemoryInfo().also { getSystemService(ActivityManager::class.java).getMemoryInfo(it) }
        val cutout = metrics.windowInsets.displayCutout
        val edges = cutout?.let {
            getString(R.string.cutout_edges, it.safeInsetLeft, it.safeInsetTop, it.safeInsetRight, it.safeInsetBottom)
        } ?: getString(R.string.no_cutout)
        val overlay = if (SystemSettings.canDrawOverlays(this)) R.string.overlay_allowed else R.string.overlay_denied
        val sharing = if (Build.VERSION.SDK_INT >= 34) R.string.check_app_sharing else R.string.no_app_sharing
        info.text = getString(R.string.device_diagnostics,
            Build.MODEL, Build.VERSION.RELEASE, Build.VERSION.SDK_INT, Build.SUPPORTED_ABIS.joinToString(),
            metrics.bounds.width(), metrics.bounds.height(), dm.densityDpi.toString(), edges,
            getSystemService(PowerManager::class.java).currentThermalStatus, (ram.availMem / 1048576).toString(),
            getString(overlay), getString(sharing))
    }

    override fun dispatchTouchEvent(event: MotionEvent): Boolean {
        if (event.actionMasked == MotionEvent.ACTION_DOWN) {
            val layer = testLayer
            val bounds = android.graphics.Rect()
            passedThrough = layer != null && layer.isShown && layer.getGlobalVisibleRect(bounds) && run {
                val point = IntArray(2)
                layer.getLocationOnScreen(point)
                bounds.offsetTo(point[0], point[1])
                bounds.contains(event.rawX.toInt(), event.rawY.toInt())
            }
        }
        return super.dispatchTouchEvent(event)
    }

    private fun clearTest() {
        passedThrough = false
        target.text = "터치 통과 시험 시작"
        info.removeCallbacks(timeout)
        releaseAll({ testLayer?.let { windowManager.removeViewImmediate(it) } })
        testLayer = null
    }
    override fun onPause() { clearTest(); super.onPause() }
}
