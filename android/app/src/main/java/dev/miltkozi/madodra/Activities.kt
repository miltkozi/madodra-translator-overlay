package dev.miltkozi.madodra

import android.Manifest
import android.app.Activity
import android.app.ForegroundServiceStartNotAllowedException
import androidx.lifecycle.MutableLiveData
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.content.res.ColorStateList
import android.media.projection.MediaProjectionConfig
import android.media.projection.MediaProjectionManager
import android.os.*
import android.provider.Settings as SystemSettings
import android.view.*
import android.widget.*
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.appcompat.app.AlertDialog
import androidx.core.net.toUri
import androidx.core.view.isVisible
import androidx.core.widget.doAfterTextChanged
import androidx.lifecycle.Lifecycle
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
    internal lateinit var panel: LinearLayout
    internal lateinit var scroll: ScrollView
    internal lateinit var result: TextView
    internal val settings by lazy { Settings(this) }
    internal val worker = Executors.newSingleThreadExecutor()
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
            Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) !=
                PackageManager.PERMISSION_GRANTED -> "공유 시작 · 앱에서 ‘번역 중지’를 누르면 공유가 끝납니다."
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
        scroll = ScrollView(this).apply { addView(panel) }
        setContentView(scroll)
        label(if (diagnostic) "기기 진단" else "마도라 번역 모바일", 26f, 0xfff2b4d3.toInt())
        if (!diagnostic) label("게임 속 일본어 대사와 메뉴를 한국어로 번역해요.", 14f)
        result = label("", 15f, 0xffc6ccff.toInt()).apply { accessibilityLiveRegion = View.ACCESSIBILITY_LIVE_REGION_POLITE }
        CaptureReceiver.channel(diagnostic).observe(this) { result.text = it }
    }

    override fun onSaveInstanceState(out: Bundle) {
        out.putBoolean("place", inPlace)
        out.putBoolean("probe", checkExclusion)
        super.onSaveInstanceState(out)
    }

    protected fun capture(place: Boolean = false, probe: Boolean = false) {
        if (!lifecycle.currentState.isAtLeast(Lifecycle.State.RESUMED) || isFinishing || isDestroyed) return
        if ((!diagnostic || probe) && !SystemSettings.canDrawOverlays(this)) {
            result.text = if (diagnostic) "다른 앱 위에 표시 권한을 먼저 허용하세요" else OVERLAY_GUIDE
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

    internal fun label(value: String, size: Float = 15f, color: Int = 0xffe3e1ed.toInt()) =
        TextView(this).apply {
            text = value
            textSize = size
            setTextColor(color)
            setPadding(0, dp(7), 0, dp(8))
            panel.addView(this)
        }

    internal fun button(caption: String, action: () -> Unit) = MaterialButton(this).apply {
        text = caption
        isAllCaps = false
        setOnClickListener { action() }
        panel.addView(this)
    }

    internal fun runTask(action: () -> String, acceptResult: () -> Boolean = { true },
                          complete: (Boolean) -> Unit = {}) {
        result.text = "확인 중…"
        worker.execute {
            val answer = runCatching(action)
            runOnUiThread {
                if (!isDestroyed && !isFinishing && acceptResult()) {
                    result.text = answer.getOrElse {
                        "FAIL · " + ((it as? TranslationError)?.kind?.description ?: "주소, 키, 용어 형식 또는 기기 상태를 확인하세요")
                    }
                    complete(answer.isSuccess)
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
    private lateinit var terms: EditText
    private lateinit var ocr: OcrSelection
    private lateinit var badge: TextView
    private lateinit var advanced: View
    private lateinit var permissions: View
    private lateinit var permissionTitle: TextView
    private lateinit var permissionHelp: TextView
    private lateinit var overlayButton: View
    private lateinit var notificationButton: View
    private lateinit var server: ServerForm
    private lateinit var playGuide: TextView
    private lateinit var updates: UpdatePanel
    private val notifications = registerForActivityResult(ActivityResultContracts.RequestPermission()) { allowed ->
        refreshPermissions()
        if (!allowed && Build.VERSION.SDK_INT >= 33) {
            result.text = NOTIFICATION_GUIDE
            if (!shouldShowRequestPermissionRationale(Manifest.permission.POST_NOTIFICATIONS)) {
                AlertDialog.Builder(this).setTitle("알림을 켜시겠어요?")
                    .setMessage("알림 없이도 번역할 수 있어요. 게임 중 알림에서 번역을 중지하려면 앱 알림 설정을 켜세요.")
                    .setNegativeButton("취소", null)
                    .setPositiveButton("설정 열기") { _, _ ->
                        openPermissionSettings(Intent(SystemSettings.ACTION_APP_NOTIFICATION_SETTINGS)
                            .putExtra(SystemSettings.EXTRA_APP_PACKAGE, packageName), NOTIFICATION_SETTINGS_ERROR)
                    }.show()
            }
        }
    }

    override fun onSaveInstanceState(out: Bundle) {
        out.putBoolean("liveChecked", place.isChecked)
        out.putBoolean("advanced", advanced.isVisible)
        out.putBoolean("automatic", ocr.automatic)
        out.putString(OcrChoice.PREFERENCE, ocr.engine.key)
        out.putString(OcrAccelerator.PREFERENCE, ocr.accelerator.key)
        if (terms.length() <= 65536) out.putString("terms", terms.text.toString())
        updates.saveState(out)
        server.saveState(out)
        super.onSaveInstanceState(out)
    }

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        ocr = restoreSelection(settings.selection, settings.recommended,
            state?.takeIf { it.containsKey("automatic") }?.getBoolean("automatic"),
            state?.getString(OcrChoice.PREFERENCE), state?.getString(OcrAccelerator.PREFERENCE))
        result.apply {
            background = roundedSurface(0xff25243e.toInt(), 0xff494568.toInt())
            setPadding(dp(14), dp(12), dp(14), dp(12))
        }
        badge = label(ocr.summary, 14f, lavender)
        permissions = section(card = true) { permissionControls() }
        server = ServerForm(this, state)
        section(card = true, accent = true) { playControls() }
        val toggle = secondary("⚙ 고급 설정") {}
        advanced = section(card = true) { advancedControls(state) }
        fun expand(show: Boolean) {
            advanced.isVisible = show
            toggle.text = if (show) "⚙ 고급 설정 접기  ▴" else "⚙ 고급 설정  ▾"
        }
        expand(state?.getBoolean("advanced") == true)
        toggle.setOnClickListener { expand(!advanced.isVisible) }
        server.refresh()
        runTask({
            MobileCore().use { it.load(settings.glossary()) }
            CaptureReceiver.channel(false).value ?: "준비를 마치면 ‘번역 시작하기’를 눌러 주세요."
        })
    }

    override fun onResume() {
        super.onResume()
        refreshPermissions()
    }

    // Reuse Screen's controls inside nested columns, including the existing update section.
    internal fun section(card: Boolean = false, accent: Boolean = false, build: () -> Unit): LinearLayout {
        val parent = panel
        val column = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            if (card) {
                background = if (accent) roundedSurface(0xff2a2541.toInt(), 0xff8374ba.toInt())
                    else roundedSurface(0xff1e2030.toInt(), 0xff3e4056.toInt())
                setPadding(dp(16), dp(10), dp(16), dp(12))
            }
        }
        parent.addView(column, LinearLayout.LayoutParams(-1, -2).apply {
            if (card) bottomMargin = dp(12)
        })
        panel = column
        try { build() } finally { panel = parent }
        return column
    }

    internal fun secondary(caption: String, action: () -> Unit) = button(caption, action).apply {
        backgroundTintList = ColorStateList.valueOf(0xff373650.toInt())
        setTextColor(0xffe7e3ff.toInt())
        cornerRadius = dp(12)
    }

    internal fun field(name: String) = EditText(this).apply {
        hint = name
        isSingleLine = true
        isSaveEnabled = false
        minHeight = dp(48)
        panel.addView(this)
    }

    internal fun guide(message: String, target: View? = null) {
        result.text = message
        if (target != null) Toast.makeText(this, message, Toast.LENGTH_LONG).show()
        scroll.post { scroll.smoothScrollTo(0, target?.let { it.top - dp(8) } ?: 0) }
    }

    private fun openPermissionSettings(intent: Intent, failure: String) {
        runCatching { startActivity(intent) }.recoverCatching {
            startActivity(Intent(SystemSettings.ACTION_APPLICATION_DETAILS_SETTINGS, "package:$packageName".toUri()))
        }.onFailure { guide(failure) }
    }

    private fun permissionControls() {
        permissionTitle = label("", 18f)
        permissionHelp = label("", 14f)
        overlayButton = button("다른 앱 위에 표시 허용") {
            openPermissionSettings(Intent(SystemSettings.ACTION_MANAGE_OVERLAY_PERMISSION, "package:$packageName".toUri()),
                OVERLAY_SETTINGS_ERROR)
        }
        notificationButton = button("알림 허용") {
            if (Build.VERSION.SDK_INT >= 33) notifications.launch(Manifest.permission.POST_NOTIFICATIONS)
        }
    }

    private fun refreshPermissions(): PermissionState {
        val state = permissionState(Build.VERSION.SDK_INT, SystemSettings.canDrawOverlays(this),
            Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) ==
                PackageManager.PERMISSION_GRANTED)
        permissionTitle.text = if (state.complete) "✅ 1단계 · 권한 준비 완료" else "1단계 · 권한 허용"
        permissionTitle.setTextColor(if (state.complete) readyGreen else lavender)
        permissionHelp.isVisible = !state.complete
        permissionHelp.text = when {
            !state.overlay && !state.notifications -> "게임 위에 표시하려면 표시 권한이 필요해요. 알림은 선택 사항입니다."
            !state.overlay -> "설정에서 마도라가 게임 위에 번역을 표시하도록 허용하세요."
            else -> NOTIFICATION_GUIDE
        }
        overlayButton.isVisible = !state.overlay
        notificationButton.isVisible = !state.notifications
        state.updatedGuide(result.text.toString())?.let { result.text = it }
        return state
    }

    private fun playControls() {
        label("3단계 · 게임 번역 시작", 20f, lavender)
        playGuide = label("")
        button("▶ 번역 시작하기") {
            if (!refreshPermissions().canStart) guide(OVERLAY_GUIDE, permissions)
            else server.refresh(begin = true)
        }.apply {
            textSize = 21f
            minHeight = dp(72)
            cornerRadius = dp(16)
            backgroundTintList = ColorStateList.valueOf(lavender)
            setTextColor(0xff241941.toInt())
        }
        val stopIntent = Intent(this, CaptureService::class.java)
        secondary("■ 번역 중지") {
            server.cancelStart()
            stopService(stopIntent)
            guide("번역을 중지했습니다.")
        }
        label("글자는 기기에서 인식하며 인식한 글자와 문맥, 해당 용어만 선택한 서버로 보냅니다. 민감한 화면에서는 공유를 중지하세요.", 13f)
    }

    internal fun saveAdvanced(start: ServerChecks.Request? = null) {
        if (start == null) server.cancelStart()
        val custom = terms.text.toString()
        val selected = ocr
        scroll.smoothScrollTo(0, 0)
        runTask({
            if (start != null) {
                if (!server.stillSaving(start)) return@runTask "번역 시작을 취소했습니다."
                settings.saveServer(start.config, "", custom, selected)
            } else settings.saveAdvanced(custom, selected)
            "고급 설정 저장 완료 · 다음 공유부터 적용"
        }, acceptResult = { start == null || server.finishStart(start) }) { success ->
            if (start != null) when {
                !success -> server.refresh()
                !refreshPermissions().canStart -> guide(OVERLAY_GUIDE, permissions)
                else -> capture(place.isChecked)
            }
        }
    }

    private fun advancedControls(state: Bundle?) {
        label("문자 인식 모드", 18f, lavender)
        val automatic = MaterialSwitch(this).apply {
            text = "자동 추천"
            panel.addView(this)
        }
        val engines = RadioGroup(this)
        val accelerators = RadioGroup(this)
        fun radio(group: RadioGroup, caption: String, checked: () -> Unit) {
            group.addView(RadioButton(this).apply {
                id = View.generateViewId()
                isSaveEnabled = false
                text = caption
                minHeight = dp(48)
                setOnClickListener { checked() }
            })
        }
        val reset = secondary("자동 추천으로 복원") {}
        label("문자 인식 엔진", 16f)
        panel.addView(engines)
        label("검출 가속 · ML Kit에는 적용되지 않음", 16f)
        panel.addView(accelerators)
        fun display(selected: OcrSelection) {
            if (ocr != selected) server.cancelStart()
            ocr = selected
            badge.text = selected.summary
            automatic.isChecked = selected.automatic
            reset.isVisible = !selected.automatic
            engines.check(engines.getChildAt(selected.engine.ordinal).id)
            accelerators.check(accelerators.getChildAt(selected.accelerator.ordinal).id)
            accelerators.isVisible = selected.engine != OcrChoice.MLKIT
        }
        OcrChoice.entries.forEach { engine ->
            radio(engines, engine.title) { display(ocr.copy(engine = engine, automatic = false)) }
        }
        OcrAccelerator.entries.forEach { backend ->
            radio(accelerators, backend.title) { display(ocr.copy(accelerator = backend, automatic = false)) }
        }
        automatic.setOnCheckedChangeListener { _, checked ->
            if (checked != ocr.automatic) display(if (checked) settings.recommended else ocr.copy(automatic = false))
        }
        reset.setOnClickListener { display(settings.recommended) }
        display(ocr)

        place = MaterialSwitch(this).apply {
            text = "실시간 원본 치환 (단일 앱 공유)"
            isChecked = liveSwitchChecked(Build.VERSION.SDK_INT, state?.getBoolean("liveChecked", true))
            isVisible = Build.VERSION.SDK_INT >= 34
            panel.addView(this)
        }
        fun showGuide(live: Boolean) {
            playGuide.text = if (live)
                "버튼을 누른 뒤 뜨는 창에서 ‘단일 앱’을 선택하고 게임을 고르면 대사와 메뉴가 자동으로 번역됩니다."
            else "화면 공유를 허용하고 게임으로 전환하세요. 대사는 자동 번역되며 메뉴는 ‘UI 스캔’을 누르면 번역됩니다."
        }
        showGuide(place.isChecked)
        place.setOnCheckedChangeListener { _, checked -> server.cancelStart(); showGuide(checked) }
        label(if (Build.VERSION.SDK_INT >= 34)
            "단일 앱 공유를 확인하면 대사와 메뉴를 자동 번역합니다. 대사만 보려면 스토리를 누르세요. 전체 화면 공유 또는 확인 실패 시 자막과 1회 스캔을 사용합니다."
        else "스토리는 대사를 자동 번역합니다. UI 스캔을 누르면 한 장만 번역하며 스크롤 후 다시 누를 수 있습니다.", 13f)
        label("개인 용어집 · 기본 1,052개보다 우선", 17f, lavender)
        terms = field("예시   まどか => 마도카").apply {
            isSingleLine = false
            minLines = 3
            maxLines = 8
            setText(state?.getString("terms") ?: settings.overrides)
        }
        terms.doAfterTextChanged { server.cancelStart() }
        button("고급 설정 저장") { saveAdvanced() }
        secondary("기기 진단 및 연결 테스트") {
            startActivity(Intent(this, DiagnosticActivity::class.java)
                .putExtra(OcrChoice.PREFERENCE, ocr.engine.key)
                .putExtra(OcrAccelerator.PREFERENCE, ocr.accelerator.key)
                .putExtra("automatic", ocr.automatic))
        }
        updates = UpdatePanel(this, state)
    }

    override fun onPause() {
        server.cancelStart()
        super.onPause()
    }

    override fun onDestroy() {
        updates.close()
        super.onDestroy()
    }
}
