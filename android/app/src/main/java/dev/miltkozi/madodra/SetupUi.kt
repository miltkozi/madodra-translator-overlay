package dev.miltkozi.madodra

import android.content.Context
import android.graphics.drawable.GradientDrawable
import android.view.View
import android.view.ViewGroup
import android.widget.ArrayAdapter
import android.widget.TextView

internal data class PermissionState(val overlay: Boolean, val notifications: Boolean) {
    val complete get() = overlay && notifications
    val canStart get() = overlay

    fun updatedGuide(current: String): String? {
        // Only replace a prompt for the permission that was granted.
        val resolved = when (current) {
            OVERLAY_GUIDE, OVERLAY_SETTINGS_ERROR -> overlay
            NOTIFICATION_GUIDE, NOTIFICATION_SETTINGS_ERROR, OVERLAY_READY -> notifications
            else -> false
        }
        return when {
            !resolved -> null
            complete -> "1단계 · 권한 준비 완료"
            overlay -> OVERLAY_READY
            else -> OVERLAY_GUIDE
        }
    }
}

internal const val OVERLAY_GUIDE = "먼저 1단계에서 ‘다른 앱 위에 표시’를 허용해 주세요."
internal const val OVERLAY_READY = "표시 권한을 허용했습니다. 알림 없이도 번역을 시작할 수 있어요."
internal const val NOTIFICATION_GUIDE = "알림은 선택 사항입니다. 게임 중 알림에서 번역을 중지하려면 허용하세요."
internal const val OVERLAY_SETTINGS_ERROR = "설정을 열 수 없어요. 휴대폰 설정에서 ‘다른 앱 위에 표시’를 찾아 마도라를 허용해 주세요."
internal const val NOTIFICATION_SETTINGS_ERROR = "휴대폰 설정에서 마도라의 알림을 켤 수 있어요. 알림 없이도 번역할 수 있습니다."
internal const val DAMAGED_KEY_GUIDE = "저장 키를 읽을 수 없어요. 새 API 키를 입력해 저장하거나 ‘저장 키 삭제’를 눌러 주세요."

internal fun permissionState(api: Int, overlay: Boolean, notifications: Boolean) =
    PermissionState(overlay, api < 33 || notifications)

// Main thread only. A save/probe callback can request another check while
// the user's start check is still queued on the same worker.
internal class ServerChecks {
    class Request(val config: Configuration, val begin: Boolean)
    private var pending: Request? = null
    @Volatile private var saving: Request? = null
    fun stillSaving(request: Request) = saving === request
    val isSaving get() = saving != null
    val hasStart get() = pending?.begin == true || isSaving

    fun request(config: Configuration, begin: Boolean = false): Request {
        saving = null
        val previous = pending
        val start = begin || (previous != null && previous.begin && previous.config == config)
        return Request(config, start).also { pending = it }
    }

    fun accept(request: Request, current: Configuration, ready: Boolean): Boolean {
        if (pending !== request) return false
        pending = null
        if (request.config != current) return false
        if (request.begin && ready) saving = request
        return true
    }

    // Consume only the matching save. A late callback must not clear a newer start.
    fun finishStart(request: Request, current: Configuration): Boolean {
        if (saving !== request) return false
        saving = null
        return request.config == current
    }

    fun invalidate() {
        pending = null
        saving = null
    }
}

internal data class ServerState(
    val configured: Boolean = false, val needsKey: Boolean = false, val key: StoredKey = StoredKey.MISSING
) {
    val hasKey get() = key != StoredKey.MISSING
    val ready get() = configured && key != StoredKey.DAMAGED && (!needsKey || key == StoredKey.VALID)
    fun collapsed(editing: Boolean) = ready && !editing && key != StoredKey.ORPHANED
}

internal fun serverAddress(provider: Provider, url: String, deeplPro: Boolean) = when (provider) {
    Provider.DEEPL -> if (deeplPro) DEEPL_PRO else provider.defaultUrl
    else -> url.trim()
}

internal fun restoreSelection(saved: OcrSelection, recommended: OcrSelection, automatic: Boolean?,
                              engine: String?, accelerator: String?): OcrSelection = when {
    automatic == true -> recommended
    engine == null && accelerator == null -> saved
    else -> OcrSelection(OcrChoice.fromKey(engine ?: saved.engine.key),
        OcrAccelerator.fromKey(accelerator ?: saved.accelerator.key), automatic = false)
}

internal val OcrSelection.summary: String get() {
    val name = when (engine) {
        OcrChoice.ONNX_V6_SMALL -> "v6 Small"
        OcrChoice.ONNX_HYBRID_5S -> "Hybrid 5S"
        OcrChoice.MLKIT -> "ML Kit 일본어"
    }
    val details = when {
        engine == OcrChoice.MLKIT -> name
        automatic && accelerator == OcrAccelerator.NPU -> "스냅드래곤 NPU · $name"
        else -> "$name · ${accelerator.name}"
    }
    return "문자 인식: " + (if (automatic) "자동 추천" else "수동") + " ($details)"
}

internal val Provider.guide get() = when (this) {
    Provider.ON_DEVICE -> "공식 모델을 한 번 내려받으면 기기에서 번역합니다. 자동 모드는 Hexagon NPU를 먼저 시도하고, 사용할 수 없으면 CPU로 전환합니다."
    Provider.PLAMO -> "직접 실행한 PLaMo 서버 주소를 입력하세요. 서버가 없다면 위 목록에서 다른 번역 서비스를 선택하세요."
    Provider.PFN_PLAMO -> "PFN에서 발급받은 API 키로 PLaMo를 사용합니다. HTTPS 주소를 입력하세요."
    Provider.OPENAI -> "OpenAI 호환 서비스의 주소, 모델 이름과 API 키를 입력하세요. 기본 주소는 OpenRouter입니다."
    Provider.AZURE -> "Microsoft 번역 서비스의 키를 입력하세요. 리전이 있으면 함께 입력하세요."
    Provider.GOOGLE -> "Google Cloud에서 번역 API를 켜고 발급받은 키를 입력하세요."
    Provider.DEEPL -> "DeepL API 키를 입력하세요. Growth 또는 Pro 요금제라면 아래 스위치를 켜세요."
} + when (this) {
    Provider.PLAMO, Provider.OPENAI -> "\n사설망 HTTP는 암호화되지 않습니다. 신뢰하는 네트워크만 사용하세요."
    Provider.AZURE, Provider.PFN_PLAMO -> "\n연결 테스트는 짧은 문장을 번역합니다."
    else -> ""
}

// The platform spinner row forces a single line even at large font scales.
internal class ProviderAdapter(context: Context) :
    ArrayAdapter<String>(context, android.R.layout.simple_spinner_item, Provider.entries.map { it.title }) {
    override fun getView(position: Int, convertView: View?, parent: ViewGroup): View {
        val row = convertView as? TextView ?: TextView(context).apply {
            textSize = 16f
            setTextColor(0xfff0edff.toInt())
            setPadding(context.dp(8), context.dp(12), context.dp(8), context.dp(12))
            minHeight = context.dp(48)
        }
        row.text = getItem(position)
        return row
    }

    override fun getDropDownView(position: Int, convertView: View?, parent: ViewGroup) =
        getView(position, convertView, parent)
}

internal const val TRIAL_NOTICE = "plamo-3.0-translate-trial은 2027-01-31에 종료됩니다. 이후에는 요금을 확인하고 " +
    "모델을 plamo-3.0-translate로 직접 변경하세요. 유료 모델로 자동 전환하지 않습니다."

internal val lavender = 0xffcec6ff.toInt()
internal val readyGreen = 0xff85e4be.toInt()
internal fun Context.roundedSurface(fill: Int, edge: Int) = GradientDrawable().apply {
    cornerRadius = dp(14).toFloat()
    setColor(fill)
    setStroke(dp(1), edge)
}
