package dev.miltkozi.madodra

import android.Manifest
import android.app.Activity
import android.app.ActivityManager
import android.app.ForegroundServiceStartNotAllowedException
import androidx.lifecycle.MutableLiveData
import android.content.Context
import android.content.Intent
import android.graphics.Color
import android.media.projection.MediaProjectionConfig
import android.media.projection.MediaProjectionManager
import android.net.Uri
import android.os.*
import android.provider.Settings as SystemSettings
import android.text.InputType
import android.view.*
import android.widget.*
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import com.google.android.material.button.MaterialButton
import com.google.android.material.materialswitch.MaterialSwitch
import java.util.concurrent.Executors
import kotlin.math.roundToInt

fun Context.dp(px: Int) = (px * resources.displayMetrics.density).roundToInt()
fun WindowMetrics.safe(): SafeArea {
    val inset = windowInsets.getInsetsIgnoringVisibility(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout())
    return SafeArea(inset.left, inset.top, inset.right, inset.bottom)
}

// Receivers live as long as the service. Lifecycle-bound observers detach on rotation.
internal class CaptureReceiver(private val diagnostic: Boolean) : ResultReceiver(Handler(Looper.getMainLooper())) {
    companion object {
        private val capture = MutableLiveData<String>()
        private val measurement = MutableLiveData<String>()
        fun channel(diagnostic: Boolean) = if (diagnostic) measurement else capture
    }
    override fun onReceiveResult(resultCode: Int, data: Bundle?) {
        data?.getString("status")?.let { channel(diagnostic).value = it }
    }
}

internal class ServiceStatus {
    var receiver: ResultReceiver? = null
    fun finish(message: String) {
        val target = receiver ?: return
        receiver = null
        releaseAll({ target.send(0, Bundle().apply { putString("status", message) }) })
    }
}

internal fun launchProjection(start: () -> Unit): String? = try {
    start()
    null
} catch (_: ForegroundServiceStartNotAllowedException) {
    "화면 공유를 시작할 수 없습니다. 앱을 열고 다시 시도하세요."
} catch (_: SecurityException) {
    "화면 공유 권한을 확인하고 다시 시도하세요."
}

abstract class Screen : AppCompatActivity() {
    protected lateinit var panel: LinearLayout
    protected lateinit var result: TextView
    protected val settings by lazy { Settings(this) }
    private val worker = Executors.newSingleThreadExecutor()
    private var diagnostic = false
    private var inPlace = false
    private var checkExclusion = false
    private val consent = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { answer ->
        if (answer.resultCode != Activity.RESULT_OK || answer.data == null) {
            result.text = "화면 공유 취소됨"
            return@registerForActivityResult
        }
        val failure = launchProjection {
            startForegroundService(Intent(this, CaptureService::class.java)
                .putExtra("consent", answer.data).putExtra("diagnostic", diagnostic)
                .putExtra("probe", checkExclusion).putExtra("place", inPlace).putExtra("receiver", CaptureReceiver(diagnostic)))
        }
        CaptureReceiver.channel(diagnostic).value = failure ?: when {
            checkExclusion -> "단일 앱 오버레이 제외 확인 중…"
            diagnostic && Build.VERSION.SDK_INT < 34 -> "5초 후 한 프레임을 검사합니다. 지금 게임으로 전환하세요."
            diagnostic -> "첫 프레임 대기 중…"
            else -> "공유 시작 · 알림에서 중지할 수 있습니다"
        }
    }

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        diagnostic = this is DiagnosticActivity
        inPlace = state?.getBoolean("place") == true
        checkExclusion = state?.getBoolean("probe") == true
        panel = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setOnApplyWindowInsetsListener { v, insets ->
                val i = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout() or WindowInsets.Type.ime())
                v.setPadding(i.left + dp(22), i.top + dp(20), i.right + dp(22), i.bottom + dp(28))
                insets
            }
        }
        setContentView(ScrollView(this).apply { addView(panel) })
        label(if (diagnostic) "기기 진단" else "마도라 번역 모바일", 26f, 0xfff2b4d3.toInt())
        result = label("", 15f, 0xffc6ccff.toInt()).apply { accessibilityLiveRegion = View.ACCESSIBILITY_LIVE_REGION_POLITE }
        CaptureReceiver.channel(diagnostic).observe(this) { result.text = it }
    }

    override fun onSaveInstanceState(out: Bundle) {
        out.putBoolean("place", inPlace)
        out.putBoolean("probe", checkExclusion)
        super.onSaveInstanceState(out)
    }

    protected fun capture(place: Boolean = false, probe: Boolean = false) {
        if ((!diagnostic || probe) && !SystemSettings.canDrawOverlays(this)) {
            result.text = "다른 앱 위에 표시 권한을 먼저 허용하세요"
            return
        }
        inPlace = place
        checkExclusion = probe
        val manager = getSystemService(MediaProjectionManager::class.java)
        val intent = if (Build.VERSION.SDK_INT >= 34)
            manager.createScreenCaptureIntent(MediaProjectionConfig.createConfigForUserChoice())
        else manager.createScreenCaptureIntent()
        consent.launch(intent)
    }

    protected fun label(value: String, size: Float = 15f, color: Int = 0xffe3e1ed.toInt()) =
        TextView(this).apply {
            text = value
            textSize = size
            setTextColor(color)
            setPadding(0, dp(7), 0, dp(8))
            panel.addView(this)
        }

    protected fun button(caption: String, action: () -> Unit) = MaterialButton(this).apply {
        text = caption
        isAllCaps = false
        setOnClickListener { action() }
        panel.addView(this)
    }

    protected fun runTask(action: () -> String, success: () -> Unit = {}) {
        result.text = "확인 중…"
        worker.execute {
            val answer = runCatching(action)
            runOnUiThread {
                if (!isDestroyed) {
                    result.text = answer.getOrElse {
                        "FAIL · " + ((it as? TranslationError)?.kind?.description ?: "주소, 키, 용어 형식 또는 기기 상태를 확인하세요")
                    }
                    if (answer.isSuccess) success()
                }
            }
        }
    }

    override fun onDestroy() {
        worker.shutdownNow()
        super.onDestroy()
    }
}

internal fun liveSwitchChecked(api: Int, saved: Boolean?) = api >= 34 && saved != false

class MainActivity : Screen() {
    private lateinit var place: MaterialSwitch
    override fun onSaveInstanceState(out: Bundle) {
        out.putBoolean("liveChecked", place.isChecked)
        super.onSaveInstanceState(out)
    }
    private val notifications = registerForActivityResult(ActivityResultContracts.RequestPermission()) {}
    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        label("일본어 → 한국어   ·   기기 내 OCR\n화면 공유 중 인식한 글자와 문맥, 해당 용어만 선택한 서버로 보냅니다. 민감한 화면에서는 공유를 중지하세요.")
        button("표시 권한 설정") {
            startActivity(Intent(SystemSettings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:$packageName")))
        }
        if (Build.VERSION.SDK_INT >= 33) button("중지 알림 허용") { notifications.launch(Manifest.permission.POST_NOTIFICATIONS) }
        place = MaterialSwitch(this).apply {
            text = "실시간 원본 치환 (단일 앱 공유)"
            isChecked = liveSwitchChecked(Build.VERSION.SDK_INT, state?.getBoolean("liveChecked", true))
            visibility = if (Build.VERSION.SDK_INT >= 34) View.VISIBLE else View.GONE
            panel.addView(this)
        }
        label(if (Build.VERSION.SDK_INT >= 34)
            "게임 한 개를 공유하세요. 확인 후 자동 모드에서 대사와 메뉴를 함께 번역합니다. 대사만 보려면 스토리를 누르세요. 전체 화면 공유 또는 확인 실패 시 자막과 1회 스캔을 사용합니다."
        else "스토리는 대사를 자동 번역합니다. UI 스캔을 누르면 한 장만 번역하며 스크롤 후 다시 누를 수 있습니다.", 13f)
        val start = button("설정 저장 후 번역 시작") {}
        val stopIntent = Intent(this, CaptureService::class.java)
        button("공유 중지") { stopService(stopIntent); result.text = "중지됨" }
        button("기기 진단 및 연결 테스트") { startActivity(Intent(this, DiagnosticActivity::class.java)) }

        label("번역 서버", 20f)
        val warning = label("", 14f, 0xffffcc99.toInt())
        fun checkSettings() {
            warning.text = if (settings.needsRepair) "일부 저장 설정을 읽지 못했습니다. 기본값을 확인하고 다시 저장하세요." else ""
            warning.visibility = if (settings.needsRepair) View.VISIBLE else View.GONE
        }
        val picker = Spinner(this).apply {
            adapter = ArrayAdapter(this@MainActivity, android.R.layout.simple_spinner_dropdown_item, Provider.entries.map { it.title })
            panel.addView(this, -1, dp(52))
        }
        fun field(name: String) = EditText(this).apply {
            hint = name
            isSingleLine = true
            isSaveEnabled = false
            panel.addView(this)
        }
        val url = field("서버 주소")
        val model = field("모델")
        val region = field("Azure 리전 (선택)")
        val pro = MaterialSwitch(this).apply { text = "DeepL   Developer / Free  →  Growth / Pro"; panel.addView(this) }
        val key = field("새 API 키 · 공란이면 이 서버의 저장 키 유지").apply {
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
            importantForAutofill = View.IMPORTANT_FOR_AUTOFILL_NO_EXCLUDE_DESCENDANTS
            imeOptions = imeOptions or android.view.inputmethod.EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
        }
        label("사설망 HTTP는 암호화되지 않습니다. 신뢰하는 네트워크만 사용하세요.", 13f)
        fun provider() = Provider.entries[picker.selectedItemPosition]
        fun showProvider(p: Provider) {
            val c = settings.configuration(p)
            checkSettings()
            key.text.clear()
            url.setText(c.url)
            model.setText(c.model)
            region.setText(c.region)
            pro.isChecked = c.url == DEEPL_PRO
            pro.visibility = if (p == Provider.DEEPL) View.VISIBLE else View.GONE
            url.visibility = if (p == Provider.PLAMO || p == Provider.OPENAI) View.VISIBLE else View.GONE
            model.visibility = url.visibility
            region.visibility = if (p == Provider.AZURE) View.VISIBLE else View.GONE
        }
        picker.setSelection(settings.selected.ordinal)
        picker.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onItemSelected(parent: AdapterView<*>, v: View?, position: Int, id: Long) = showProvider(Provider.entries[position])
            override fun onNothingSelected(parent: AdapterView<*>) {}
        }
        showProvider(settings.selected)
        fun config(): Configuration {
            val p = provider()
            val address = if (p == Provider.DEEPL) (if (pro.isChecked) DEEPL_PRO else p.defaultUrl) else url.text.toString().trim()
            return Configuration(p, address, model.text.toString().trim(), region.text.toString().trim())
        }
        button("이 서버의 저장 키 삭제") {
            val c = config()
            key.text.clear()
            runTask({ settings.forget(c); "저장 키 삭제 완료" })
        }
        label("개인 용어집  ·  기본 868개보다 우선", 17f)
        val terms = field("예시   まどか => 마도카").apply {
            isSingleLine = false
            minLines = 3
            maxLines = 8
            setText(settings.overrides)
        }
        checkSettings()
        fun save(begin: Boolean) {
            val c = config()
            val secret = key.text.toString().trim()
            val custom = terms.text.toString()
            key.text.clear()
            (panel.parent as ScrollView).smoothScrollTo(0, 0)
            runTask({ settings.save(c, secret, custom); "저장 완료 · 다음 공유부터 적용" }) {
                checkSettings()
                if (begin) capture(place.isChecked)
            }
        }
        start.setOnClickListener { save(true) }
        button("설정 저장") { save(false) }
        runTask({
            MobileCore().use { it.load(settings.glossary()) }
            CaptureReceiver.channel(false).value ?: "스토리 자막 준비 완료"
        })
    }
}

class DiagnosticActivity : Screen() {
    private lateinit var info: TextView
    private var testLayer: View? = null
    private lateinit var target: MaterialButton
    private var passedThrough = false
    private val timeout = Runnable { clearTest(); result.text = "시간 초과 · 다시 시도하세요" }

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        info = label("", 14f)
        button("JNI 코어 자체 검사") {
            runTask({
                val start = SystemClock.elapsedRealtime()
                val count = runCatching { MobileCore().use { it.selfTest(MobileCore.bundled(this)) } }.getOrNull()
                val status = if (count == 868) "PASS · 용어 $count" else "FAIL · 코어 검사"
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
                }.onFailure { result.text = "FAIL · 표시 권한 확인" }
            }
        }
        button("현재 번역 서버 연결 테스트") {
            runTask({ MobileCore().use { settings.backend(it).probe() }; "PASS · ${settings.selected.title}" })
        }
        label("Azure 검사는 일본어 한 글자를 번역합니다.", 13f)
        button("뒤로") { finish() }
    }

    override fun onResume() {
        super.onResume()
        val metrics = windowManager.currentWindowMetrics
        val dm = resources.displayMetrics
        val ram = ActivityManager.MemoryInfo().also { getSystemService(ActivityManager::class.java).getMemoryInfo(it) }
        val cutout = metrics.windowInsets.displayCutout
        val edges = cutout?.let { "${it.safeInsetLeft} / ${it.safeInsetTop} / ${it.safeInsetRight} / ${it.safeInsetBottom}" } ?: "없음"
        info.text = """
            ${Build.MODEL} · Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})
            ${Build.SUPPORTED_ABIS.joinToString()}
            ${metrics.bounds.width()} × ${metrics.bounds.height()} · ${dm.densityDpi} dpi
            컷아웃 (좌/상/우/하)  $edges
            열 상태  ${getSystemService(PowerManager::class.java).currentThermalStatus} · 여유 RAM ${ram.availMem / 1048576} MiB
            오버레이  ${if (SystemSettings.canDrawOverlays(this)) "허용" else "미허용"}
            단일 앱 공유  ${if (Build.VERSION.SDK_INT >= 34) "선택 지원 여부 확인 (14 QPR2+)" else "미지원"}
        """.trimIndent()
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
