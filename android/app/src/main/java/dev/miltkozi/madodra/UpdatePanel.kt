package dev.miltkozi.madodra

import android.content.Intent
import android.os.Bundle
import android.provider.Settings as SystemSettings
import android.view.View
import androidx.appcompat.app.AlertDialog
import androidx.core.content.FileProvider
import androidx.core.net.toUri
import androidx.lifecycle.Lifecycle
import java.io.File
import java.util.concurrent.Executors

internal class UpdatePanel(host: MainActivity, state: Bundle?) : AutoCloseable {
    private val updateWorker = Executors.newSingleThreadExecutor()
    private val updater = AppUpdater(File(host.cacheDir, "updates"))
    private var available = VerifiedRelease.restore(state?.getStringArray("verifiedUpdate"), BuildConfig.VERSION_NAME)
    private var checking = false

    fun saveState(out: Bundle) {
        out.putStringArray("verifiedUpdate", available?.snapshot())
        out.putBoolean("checkUpdate", checking)
    }

    init {
        host.build(state)
    }

    private fun MainActivity.build(state: Bundle?) {
        label("업데이트", 20f)
        label("현재 버전 v${BuildConfig.VERSION_NAME}", 14f)
        val check = button("업데이트 확인") {}
        val status = label("GitHub 정식 릴리스를 확인합니다.", 14f).apply {
            accessibilityLiveRegion = View.ACCESSIBILITY_LIVE_REGION_POLITE
        }
        val install = button("업데이트 다운로드 및 설치") {}.apply { isEnabled = available != null }
        fun description(update: VerifiedRelease) = "새 버전 v${update.release.tag.removePrefix("v")} 있음"
        available?.let { status.text = description(it) }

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
                        val message = (it as? UpdateError)?.message ?: "업데이트 실패 · 네트워크와 저장 공간을 확인하세요."
                        val previous = available
                        status.text = if (checking && previous != null) "$message\n${description(previous)}" else message
                    }
                    checking = false
                    check.isEnabled = true
                    install.isEnabled = available != null
                }
            }
        }
        check.setOnClickListener {
            checking = true
            runUpdate("릴리스 및 SHA-256 확인 중…") {
                val found = updater.check()
                return@runUpdate {
                    available = found
                    status.text = if (found == null) "최신 버전입니다 (v${BuildConfig.VERSION_NAME})"
                    else description(found)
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
        // Resume an interrupted check. Only a successful response replaces the candidate.
        if (state?.getBoolean("checkUpdate") == true) check.performClick()
    }

    override fun close() {
        updater.close()
        updateWorker.shutdownNow()
    }
}
