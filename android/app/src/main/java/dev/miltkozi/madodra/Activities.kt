package dev.miltkozi.madodra

import android.Manifest
import android.app.Activity
import android.app.ActivityManager
import android.app.ForegroundServiceStartNotAllowedException
import androidx.lifecycle.MutableLiveData
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.content.res.ColorStateList
import android.graphics.Color
import android.graphics.Canvas
import android.graphics.Paint
import android.media.projection.MediaProjectionConfig
import android.media.projection.MediaProjectionManager
import android.os.*
import android.provider.Settings as SystemSettings
import android.text.InputType
import android.view.*
import android.widget.*
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.appcompat.app.AlertDialog
import androidx.core.content.FileProvider
import androidx.core.graphics.createBitmap
import androidx.core.net.toUri
import androidx.core.view.isVisible
import androidx.core.widget.doAfterTextChanged
import androidx.lifecycle.Lifecycle
import com.google.android.material.button.MaterialButton
import com.google.android.material.materialswitch.MaterialSwitch
import java.io.File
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
    protected lateinit var scroll: ScrollView
    protected lateinit var result: TextView
    protected val settings by lazy { Settings(this) }
    protected val worker = Executors.newSingleThreadExecutor()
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

    protected fun runTask(action: () -> String, acceptResult: () -> Boolean = { true },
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
    private val updateWorker = Executors.newSingleThreadExecutor()
    private lateinit var updater: AppUpdater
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
        server = ServerForm(state)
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
    private fun section(card: Boolean = false, accent: Boolean = false, build: () -> Unit): LinearLayout {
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

    private fun secondary(caption: String, action: () -> Unit) = button(caption, action).apply {
        backgroundTintList = ColorStateList.valueOf(0xff373650.toInt())
        setTextColor(0xffe7e3ff.toInt())
        cornerRadius = dp(12)
    }

    private fun field(name: String) = EditText(this).apply {
        hint = name
        isSingleLine = true
        isSaveEnabled = false
        minHeight = dp(48)
        panel.addView(this)
    }

    private fun guide(message: String, target: View? = null) {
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

    private fun saveAdvanced(start: ServerChecks.Request? = null) {
        if (start == null) server.cancelStart()
        val custom = terms.text.toString()
        val selected = ocr
        scroll.smoothScrollTo(0, 0)
        runTask({
            if (start != null) settings.saveServer(start.config, "", custom, selected)
            else settings.saveAdvanced(custom, selected)
            "고급 설정 저장 완료 · 다음 공유부터 적용"
        }, acceptResult = { start == null || server.finishStart(start) }) { success ->
            if (start != null) when {
                !success -> server.refresh()
                !refreshPermissions().canStart -> guide(OVERLAY_GUIDE, permissions)
                else -> capture(place.isChecked)
            }
        }
    }

    private inner class ServerForm(state: Bundle?) {
        private var editing = state?.getBoolean("serverEditing") == true
        private var provider = Provider.entries.find { it.key == state?.getString("server") } ?: settings.selected
        private lateinit var title: TextView
        private lateinit var warning: TextView
        private lateinit var toggle: MaterialButton
        private lateinit var editor: View
        private lateinit var picker: Spinner
        private lateinit var hint: TextView
        private lateinit var url: EditText
        private lateinit var model: EditText
        private lateinit var region: EditText
        private lateinit var key: EditText
        private lateinit var pro: MaterialSwitch
        private lateinit var forget: View
        private lateinit var trial: TextView
        private val checks = ServerChecks()
        private val refreshLater = Runnable { refresh() }
        private val card = section(card = true) {
            title = label("2단계 · 번역 서버 확인 중…", 18f, lavender)
            warning = label("", 14f, 0xffffcc99.toInt())
            toggle = secondary("서버 설정 변경") {
                editing = !editing
                if (!editing) {
                    picker.setSelection(settings.selected.ordinal)
                    show(settings.configuration())
                }
                refresh()
            }
            trial = label(TRIAL_NOTICE, 13f, 0xffffcc99.toInt())
            editor = section {
                picker = Spinner(this@MainActivity).apply {
                    adapter = ProviderAdapter(this@MainActivity)
                    minimumHeight = dp(52)
                    panel.addView(this)
                }
                hint = label("", 14f)
                url = field("서버 주소")
                model = field("모델")
                region = field("Azure 리전 (선택)")
                pro = MaterialSwitch(this@MainActivity).apply {
                    setText(R.string.deepl_plan)
                    panel.addView(this)
                }
                key = field("API 키").apply {
                    inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
                    importantForAutofill = View.IMPORTANT_FOR_AUTOFILL_NO_EXCLUDE_DESCENDANTS
                    imeOptions = imeOptions or android.view.inputmethod.EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
                }
                button("저장 및 연결 테스트") { save(test = true) }
                secondary("저장") { save(test = false) }
                forget = secondary("저장 키 삭제") {
                    checks.invalidate()
                    val c = config()
                    key.text.clear()
                    scroll.smoothScrollTo(0, 0)
                    runTask({ settings.forget(c); "저장 키 삭제 완료" }) { refresh() }
                }
            }
        }

        init {
            warning.isVisible = false
            toggle.isVisible = false
            trial.isVisible = false
            editor.isVisible = false
            forget.isVisible = false
            picker.setSelection(provider.ordinal)
            val saved = settings.configuration(provider)
            val address = state?.getString("url") ?: saved.url
            val isPro = state?.getBoolean("deeplPro", address == DEEPL_PRO) ?: (address == DEEPL_PRO)
            show(saved.copy(url = serverAddress(provider, address, isPro),
                model = state?.getString("model") ?: saved.model, region = state?.getString("region") ?: saved.region))
            picker.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                override fun onItemSelected(parent: AdapterView<*>, v: View?, position: Int, id: Long) {
                    val selected = Provider.entries[position]
                    if (provider != selected) {
                        show(settings.configuration(selected))
                        refresh()
                    }
                }
                override fun onNothingSelected(parent: AdapterView<*>) {}
            }
            pro.setOnCheckedChangeListener { _, _ -> key.text.clear(); refresh() }
            key.doAfterTextChanged { cancelStart() }
            for (field in listOf(url, region, model)) field.doAfterTextChanged {
                invalidateChecks()
                forget.isVisible = false
                card.removeCallbacks(refreshLater)
                card.postDelayed(refreshLater, 300)
            }
        }

        fun saveState(out: Bundle) {
            out.putBoolean("serverEditing", editing)
            out.putString("server", provider.key)
            // Never put the API key in the view hierarchy or saved state.
            val address = config().url
            if (address.length <= 2048) out.putString("url", address)
            if (provider == Provider.DEEPL) out.putBoolean("deeplPro", pro.isChecked)
            if (model.length() <= 2048) out.putString("model", model.text.toString())
            if (region.length() <= 32) out.putString("region", region.text.toString())
        }

        private fun show(c: Configuration) {
            provider = c.provider
            key.text.clear()
            url.setText(c.url)
            model.setText(c.model)
            region.setText(c.region)
            pro.isChecked = c.url == DEEPL_PRO
            pro.isVisible = provider == Provider.DEEPL
            url.isVisible = provider.defaultModel.isNotEmpty()
            model.isVisible = url.isVisible
            region.isVisible = provider == Provider.AZURE
            hint.text = provider.guide
        }

        private fun config(): Configuration {
            val p = provider
            val address = serverAddress(p, url.text.toString(), pro.isChecked)
            val selectedModel = model.text.toString().trim()
            return if (p == Provider.PFN_PLAMO)
                Configuration(p, address.ifBlank { p.defaultUrl }, selectedModel.ifBlank { p.defaultModel })
            else Configuration(p, address, selectedModel, region.text.toString().trim())
        }

        private fun invalidateChecks() {
            if (checks.isSaving && result.text.toString() == "확인 중…") result.text = "번역 시작을 취소했습니다."
            checks.invalidate()
        }

        fun cancelStart() {
            if (!checks.hasStart) return
            invalidateChecks()
            refresh()
        }

        fun finishStart(request: ServerChecks.Request) = checks.finishStart(request, config())

        fun refresh(begin: Boolean = false) {
            if (isFinishing || isDestroyed) return
            card.removeCallbacks(refreshLater)
            if (!begin && checks.isSaving) invalidateChecks()
            val request = checks.request(config(), begin)
            forget.isVisible = false
            warning.isVisible = false
            worker.execute {
                val status = settings.serverState(request.config)
                runOnUiThread {
                    // Never apply a previous provider's key status to a newer draft.
                    if (isDestroyed || isFinishing) return@runOnUiThread
                    val ready = status.ready && key.text.isBlank() && !settings.needsRepair
                    if (!checks.accept(request, config(), ready)) return@runOnUiThread
                    if (request.begin && !ready) editing = true
                    display(status)
                    if (request.begin) {
                        if (ready) saveAdvanced(request)
                        else guide(if (status.key == StoredKey.DAMAGED) DAMAGED_KEY_GUIDE
                            else "2단계에서 번역 서버를 선택하고 필요한 정보를 저장해 주세요.", card)
                    }
                }
            }
        }

        private fun display(status: ServerState) {
            val damaged = status.key == StoredKey.DAMAGED
            val collapsed = status.collapsed(editing) && key.text.isBlank() && !settings.needsRepair
            title.text = if (collapsed) "✅ 2단계 · ${provider.title} 연결 준비됨" else "2단계 · 번역 서버"
            title.setTextColor(if (collapsed) readyGreen else lavender)
            warning.text = if (damaged) DAMAGED_KEY_GUIDE else "일부 저장 설정을 읽지 못했습니다. 기본값을 확인하고 다시 저장하세요."
            warning.isVisible = damaged || settings.needsRepair
            toggle.isVisible = editing || collapsed
            toggle.text = if (editing) "변경 취소" else "서버 설정 변경"
            trial.isVisible = provider == Provider.PFN_PLAMO && (!collapsed || config().model == provider.defaultModel)
            editor.isVisible = !collapsed
            forget.isVisible = status.hasKey
            key.hint = when {
                damaged -> "새 API 키"
                status.hasKey -> "새 API 키 · 비워 두면 저장 키 유지"
                status.needsKey -> "API 키 (필수)"
                else -> "API 키 (선택)"
            }
        }

        private fun save(test: Boolean) {
            checks.invalidate()
            val c = config()
            val secret = key.text.toString().trim()
            key.text.clear()
            scroll.smoothScrollTo(0, 0)
            runTask({
                settings.saveServer(c, secret)
                if (test) {
                    MobileCore().use { settings.backend(it).probe() }
                    "연결 성공 · ${c.provider.title}"
                } else "서버 저장 완료 · 다음 공유부터 적용"
            }) { success ->
                editing = !success || c != config() || key.text.isNotEmpty()
                refresh()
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
        updateSection()
    }

    private fun updateSection() {
        updater = AppUpdater(File(cacheDir, "updates"))
        label("업데이트", 20f)
        label("현재 버전 v${BuildConfig.VERSION_NAME}", 14f)
        val check = button("업데이트 확인") {}
        val status = label("GitHub 정식 릴리스를 확인합니다.", 14f).apply {
            accessibilityLiveRegion = View.ACCESSIBILITY_LIVE_REGION_POLITE
        }
        val install = button("업데이트 다운로드 및 설치") {}.apply { isEnabled = false }
        var available: VerifiedRelease? = null

        fun runUpdate(message: String, work: () -> (() -> Unit)) {
            status.text = message
            check.isEnabled = false
            install.isEnabled = false
            updateWorker.execute {
                val result = runCatching(work)
                runOnUiThread {
                    if (isDestroyed || isFinishing) {
                        updater.discardPending()
                        return@runOnUiThread
                    }
                    result.mapCatching { it() }.onFailure {
                        updater.discardPending()
                        // Never expose server text, exception messages or signed redirect URLs.
                        status.text = (it as? UpdateError)?.message ?: "업데이트 실패 · 네트워크와 저장 공간을 확인하세요."
                    }
                    check.isEnabled = true
                    install.isEnabled = available != null
                }
            }
        }
        check.setOnClickListener {
            available = null
            runUpdate("릴리스 및 SHA-256 확인 중…") {
                val found = updater.check()
                return@runUpdate {
                    available = found
                    status.text = if (found == null) "최신 버전입니다 (v${BuildConfig.VERSION_NAME})"
                    else "새 버전 v${found.release.tag.removePrefix("v")} 있음"
                }
            }
        }
        install.setOnClickListener {
            val update = available ?: return@setOnClickListener
            if (!packageManager.canRequestPackageInstalls()) {
                status.text = "설치를 허용한 뒤 돌아와 다운로드 및 설치를 다시 누르세요."
                AlertDialog.Builder(this).setTitle("업데이트 설치 허용")
                    .setMessage("GitHub에서 받은 APK를 설치하려면 설정에서 이 앱의 ‘출처를 알 수 없는 앱 설치’를 허용하세요. 돌아와 다운로드 및 설치를 다시 누르세요. 설치 후 권한을 꺼도 됩니다.")
                    .setNegativeButton("취소", null)
                    .setPositiveButton("설정 열기") { _, _ ->
                        runCatching {
                            startActivity(Intent(SystemSettings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, "package:$packageName".toUri()))
                        }.onFailure { status.text = "설치 권한 설정을 열 수 없습니다." }
                    }.show()
                return@setOnClickListener
            }
            runUpdate("APK 다운로드 중…") {
                val apk = updater.download(update) { percent ->
                    runOnUiThread {
                        if (!isDestroyed && !isFinishing)
                            status.text = if (percent < 100) "다운로드 중 · $percent%" else "APK 검증 중…"
                    }
                }
                @Suppress("DEPRECATION")
                val info = packageManager.getPackageArchiveInfo(apk.absolutePath, 0)
                if (info == null || info.packageName != packageName || info.longVersionCode <= BuildConfig.VERSION_CODE ||
                    info.versionName?.removePrefix("v") != update.release.tag.removePrefix("v"))
                    throw UpdateError("APK의 앱 ID 또는 버전이 일치하지 않습니다.")
                return@runUpdate {
                    updater.handOff(apk) {
                        if (!lifecycle.currentState.isAtLeast(Lifecycle.State.RESUMED) || !packageManager.canRequestPackageInstalls())
                            throw UpdateError("앱으로 돌아와 다운로드 및 설치를 다시 누르세요.")
                        val uri = FileProvider.getUriForFile(this, "$packageName.updater", apk)
                        val intent = Intent(Intent.ACTION_VIEW)
                            .setDataAndType(uri, "application/vnd.android.package-archive")
                            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK)
                        runCatching { startActivity(intent) }.onFailure { throw UpdateError("Android 설치 화면을 열 수 없습니다.") }
                    }
                    status.setText(R.string.update_verified)
                }
            }
        }
    }

    override fun onDestroy() {
        updater.close()
        updateWorker.shutdownNow()
        super.onDestroy()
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
            runTask({ MobileCore().use { settings.backend(it).probe() }; "PASS · ${settings.selected.title}" })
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
