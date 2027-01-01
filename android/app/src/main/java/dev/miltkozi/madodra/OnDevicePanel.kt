package dev.miltkozi.madodra

import android.app.ActivityManager
import android.view.View
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.ProgressBar
import android.widget.Spinner
import android.widget.TextView
import androidx.appcompat.app.AlertDialog
import androidx.core.view.isVisible
import androidx.lifecycle.MutableLiveData
import java.util.concurrent.CancellationException
import kotlin.concurrent.thread

// Survives rotation without retaining an Activity or putting the transfer on the settings queue.
internal object ModelTransfer {
    data class State(val busy: Boolean = false, val percent: Int = 0, val message: String = "")
    val state = MutableLiveData(State())
    private var current: ModelDownload? = null

    fun cancel() { current?.cancel() }

    fun modelDamaged() {
        if (state.value?.busy != true) state.postValue(State(message = Failure.ModelDamaged.description))
    }

    fun start(model: OnDeviceModelManager) {
        if (state.value?.busy == true) return
        val transfer = ModelDownload()
        current = transfer
        state.value = State(true, 0, "다운로드 준비 중…")
        thread(name = "plamo-download") {
            val final = try {
                model.download(transfer) { done, total, bps ->
                    val percent = (done * 100 / total).toInt()
                    val speed = "%.1f".format(java.util.Locale.ROOT, bps / 1048576.0)
                    state.postValue(State(true, percent, "$percent% · ${done / 1048576} / ${model.spec.sizeLabel} · $speed MB/s"))
                }
                State()
            } catch (_: CancellationException) {
                State(message = "다운로드 취소됨")
            } catch (failure: InsufficientModelSpace) {
                State(message = failure.message.orEmpty())
            } catch (_: Exception) {
                State(message = "다운로드 실패 · 네트워크와 저장 공간을 확인한 뒤 다시 시도하세요.")
            }
            state.postValue(final)
        }
    }
}

internal class OnDevicePanel(private val host: MainActivity, private val refresh: () -> Unit) {
    private val manager = OnDeviceModelManager(host.filesDir)
    private val supported = onDeviceSupported(host)
    private lateinit var status: TextView
    private lateinit var progress: ProgressBar
    private lateinit var download: View
    private lateinit var cancel: View
    private lateinit var delete: View
    private lateinit var selector: Spinner
    val view = with(host) {
        section {
            status = label("", 14f)
            progress = ProgressBar(host, null, android.R.attr.progressBarStyleHorizontal)
            panel.addView(progress)
            download = button("모델 다운로드 (${manager.spec.sizeLabel})") { ModelTransfer.start(manager) }
            cancel = secondary("다운로드 취소") { ModelTransfer.cancel() }
            delete = secondary("모델 삭제") {
                AlertDialog.Builder(host).setMessage("기기에 저장된 PLaMo 모델을 삭제할까요?")
                    .setNegativeButton("취소", null).setPositiveButton("삭제") { _, _ ->
                        runTask({
                            if (OnDeviceTranslator.deleteIfIdle(manager)) "모델 삭제 완료"
                            else "모델을 사용 중입니다. 화면 공유를 중지한 뒤 다시 시도하세요."
                        }) { render(); refresh() }
                    }.show()
            }
            label("번역 가속기", 14f)
            selector = Spinner(host).apply {
                adapter = ArrayAdapter(host, android.R.layout.simple_spinner_dropdown_item, OnDeviceAccel.entries.map { it.title })
                minimumHeight = dp(52)
                panel.addView(this)
            }
            val ram = ActivityManager.MemoryInfo().also { getSystemService(ActivityManager::class.java).getMemoryInfo(it) }
            if (ram.totalMem < 8_000_000_000L)
                label("메모리가 8 GB 미만인 기기에서는 게임과 함께 실행할 때 느려질 수 있어요.", 13f, 0xffffcc99.toInt())
        }
    }

    var accel: OnDeviceAccel
        get() = OnDeviceAccel.entries[selector.selectedItemPosition]
        set(value) { selector.setSelection(value.ordinal) }

    init {
        selector.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onItemSelected(parent: AdapterView<*>, v: View?, position: Int, id: Long) { refresh() }
            override fun onNothingSelected(parent: AdapterView<*>) {}
        }
        ModelTransfer.state.observe(host) {
            render()
            if (!it.busy && view.isVisible) refresh()
        }
        render()
    }

    private fun render() {
        val state = ModelTransfer.state.value ?: return
        val ready = manager.isModelReady()
        status.text = when {
            !supported -> "ARM64 Android 기기에서 사용할 수 있습니다."
            state.busy -> state.message
            ready -> "설치됨 · ${manager.spec.sizeLabel} · ${manager.spec.quant}"
            else -> listOf("미설치", state.message).filter(String::isNotEmpty).joinToString(" · ")
        }
        progress.isVisible = state.busy
        progress.progress = state.percent
        download.isVisible = supported && !ready && !state.busy
        cancel.isVisible = state.busy
        delete.isVisible = ready && !state.busy
    }
}
