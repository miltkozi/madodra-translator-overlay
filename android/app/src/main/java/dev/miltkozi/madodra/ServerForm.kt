package dev.miltkozi.madodra

import android.os.Bundle
import android.text.InputType
import android.view.View
import android.widget.*
import androidx.core.view.isVisible
import androidx.core.widget.doAfterTextChanged
import com.google.android.material.button.MaterialButton
import com.google.android.material.materialswitch.MaterialSwitch

internal fun privacyNotice(saved: Provider, draft: Provider): String {
    fun processing(p: Provider) = if (p == Provider.ON_DEVICE)
        "기기 안에서 오프라인으로 번역합니다."
    else "인식한 글자와 문맥, 해당 용어만 선택한 서버로 보냅니다."
    return buildString {
        append("저장된 설정 · ").append(processing(saved))
        if (draft != saved) {
            append("\n선택한 방식을 저장하고 새로 공유하면 ").append(processing(draft))
            append(" 선택만으로 진행 중인 공유 방식은 바뀌지 않습니다.")
        }
        append("\n민감한 화면에서는 공유를 중지하세요.")
    }
}

internal class ServerForm(private val host: MainActivity, state: Bundle?) {
    private val settings get() = host.settings
    private val result get() = host.result
    private var editing = state?.getBoolean("serverEditing") == true
    private var provider = Provider.entries.find { it.key == state?.getString("server") } ?: settings.selected
    private lateinit var heading: TextView
    private lateinit var warning: TextView
    private lateinit var toggle: MaterialButton
    private lateinit var editor: View
    private lateinit var picker: Spinner
    private lateinit var hint: TextView
    private var privacyNotice: TextView? = null

    fun bindPrivacyNotice(label: TextView) {
        privacyNotice = label
        updatePrivacyNotice()
    }

    private fun updatePrivacyNotice() {
        privacyNotice?.text = privacyNotice(settings.selected, provider)
    }
    private lateinit var url: EditText
    private lateinit var model: EditText
    private lateinit var region: EditText
    private lateinit var key: EditText
    private lateinit var local: OnDevicePanel
    private lateinit var probe: MaterialButton
    private lateinit var pro: MaterialSwitch
    private lateinit var forget: View
    private lateinit var trial: TextView
    private val checks = ServerChecks()
    private val refreshLater = Runnable { refresh() }
    private val card = with(host) {
        section(card = true) {
            heading = label("2단계 · 번역 설정 확인 중…", 18f, lavender)
            warning = label("", 14f, 0xffffcc99.toInt())
            toggle = secondary("번역 설정 변경") {
                editing = !editing
                if (!editing) {
                    picker.setSelection(settings.selected.ordinal)
                    show(settings.configuration())
                }
                refresh()
            }
            trial = label(TRIAL_NOTICE, 13f, 0xffffcc99.toInt())
            editor = section {
                picker = Spinner(host).apply {
                    adapter = ProviderAdapter(host)
                    minimumHeight = dp(52)
                    panel.addView(this)
                }
                hint = label("", 14f)
                url = field("서버 주소")
                model = field("모델")
                region = field("Azure 리전 (선택)")
                pro = MaterialSwitch(host).apply {
                    setText(R.string.deepl_plan)
                    panel.addView(this)
                }
                key = field("API 키").apply {
                    inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
                    importantForAutofill = View.IMPORTANT_FOR_AUTOFILL_NO_EXCLUDE_DESCENDANTS
                    imeOptions = imeOptions or android.view.inputmethod.EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
                }
                local = OnDevicePanel(host) { if (provider == Provider.ON_DEVICE) refresh() }
                probe = button("저장 및 연결 테스트") { save(test = true) }
                secondary("저장") { save(test = false) }
                forget = secondary("저장 키 삭제") {
                    checks.invalidate()
                    val c = config()
                    key.text.clear()
                    scroll.smoothScrollTo(0, 0)
                    runTask({ settings.forget(c); "저장 키 삭제 완료" }) { success ->
                        if (!success) result.text = "저장 키 삭제 실패 · 다시 삭제해 주세요."
                        refresh()
                    }
                }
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
        if (provider == Provider.ON_DEVICE && state != null)
            local.accel = OnDeviceAccel.fromKey(state.getString(OnDeviceAccel.PREFERENCE, saved.accel.name))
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
        if (provider == Provider.ON_DEVICE) out.putString(OnDeviceAccel.PREFERENCE, local.accel.name)
        // Never put the API key in the view hierarchy or saved state.
        val address = config().url
        if (address.length <= 2048) out.putString("url", address)
        if (provider == Provider.DEEPL) out.putBoolean("deeplPro", pro.isChecked)
        modelDraft(model.text.toString())?.let { out.putString("model", it) }
        if (region.length() <= 32) out.putString("region", region.text.toString())
    }

    private fun show(c: Configuration) {
        provider = c.provider
        updatePrivacyNotice()
        key.text.clear()
        url.setText(c.url)
        model.setText(c.model)
        region.setText(c.region)
        pro.isChecked = c.url == DEEPL_PRO
        pro.isVisible = provider == Provider.DEEPL
        url.isVisible = provider.defaultModel.isNotEmpty()
        model.isVisible = url.isVisible
        region.isVisible = provider == Provider.AZURE
        val offline = provider == Provider.ON_DEVICE
        local.view.isVisible = offline
        if (offline) local.accel = c.accel
        key.isVisible = !offline
        probe.isVisible = !offline
        hint.text = provider.guide
    }

    private fun config(): Configuration {
        val p = provider
        if (p == Provider.ON_DEVICE) return Configuration(p, accel = local.accel)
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

    fun stillSaving(request: ServerChecks.Request) = checks.stillSaving(request)

    fun finishStart(request: ServerChecks.Request) = checks.finishStart(request, config())

    fun refresh(begin: Boolean = false) {
        if (host.isFinishing || host.isDestroyed) return
        card.removeCallbacks(refreshLater)
        if (!begin && checks.isSaving) invalidateChecks()
        val request = checks.request(config(), begin)
        forget.isVisible = false
        warning.isVisible = false
        host.worker.execute {
            val status = settings.serverState(request.config)
            host.runOnUiThread {
                // Never apply a previous provider's key status to a newer draft.
                if (host.isDestroyed || host.isFinishing) return@runOnUiThread
                val ready = status.ready && key.text.isBlank() && !settings.needsRepair
                if (!checks.accept(request, config(), ready)) return@runOnUiThread
                if (request.begin && !ready) editing = true
                display(status)
                if (request.begin) {
                    if (ready) host.saveAdvanced(request)
                    else host.guide(if (provider == Provider.ON_DEVICE) "2단계에서 모델을 설치하고 가속기 설정을 저장하세요."
                        else if (status.key == StoredKey.DAMAGED) DAMAGED_KEY_GUIDE
                        else "2단계에서 번역 서버를 선택하고 필요한 정보를 저장해 주세요.", card)
                }
            }
        }
    }

    private fun display(status: ServerState) {
        updatePrivacyNotice()
        val damaged = status.key == StoredKey.DAMAGED
        val collapsed = status.collapsed(editing) && key.text.isBlank() && !settings.needsRepair
        heading.text = if (collapsed) "✅ 2단계 · ${provider.title} 준비됨" else "2단계 · 번역 방식"
        heading.setTextColor(if (collapsed) readyGreen else lavender)
        val orphaned = status.key == StoredKey.ORPHANED
        warning.text = when {
            orphaned -> "사용하지 않는 키 데이터가 남아 있습니다. ‘저장 키 삭제’를 눌러 정리하세요."
            damaged -> DAMAGED_KEY_GUIDE
            else -> "일부 저장 설정을 읽지 못했습니다. 기본값을 확인하고 다시 저장하세요."
        }
        warning.isVisible = damaged || orphaned || settings.needsRepair
        toggle.isVisible = editing || collapsed
        toggle.text = if (editing) "변경 취소" else "번역 설정 변경"
        trial.isVisible = provider == Provider.PFN_PLAMO && (!collapsed || config().model == provider.defaultModel)
        editor.isVisible = !collapsed
        forget.isVisible = status.hasKey
        key.hint = when {
            damaged -> "새 API 키"
            status.key == StoredKey.VALID -> "새 API 키 · 비워 두면 저장 키 유지"
            status.needsKey -> "API 키 (필수)"
            else -> "API 키 (선택)"
        }
    }

    private fun save(test: Boolean) {
        checks.invalidate()
        val c = config()
        val secret = key.text.toString().trim()
        key.text.clear()
        host.scroll.smoothScrollTo(0, 0)
        host.runTask({
            settings.saveServer(c, secret)
            if (test) {
                MobileCore().use { settings.backend(it).use { backend -> backend.probe() } }
                "연결 성공 · ${c.provider.title}"
            } else "번역 설정 저장 완료 · 다음 공유부터 적용"
        }) { success ->
            editing = !success || c != config() || key.text.isNotEmpty()
            refresh()
        }
    }
}
