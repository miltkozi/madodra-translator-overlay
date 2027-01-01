package dev.miltkozi.madodra

import android.content.Context
import org.json.JSONObject
import java.io.Closeable
import java.io.File
import java.util.concurrent.CancellationException

internal fun onDeviceSupported(context: Context) = File(context.applicationInfo.nativeLibraryDir, "libllama.so").isFile

internal fun plamoMaxTokens(task: JSONObject): Int {
    if (task.optBoolean("dialogue")) return 512
    // Count source characters only. Prompt tags and glossary entries can dwarf a short label.
    val input = task.getString("input")
    return (input.codePointCount(0, input.length) * 3 + 24).coerceIn(48, 384)
}

internal interface LocalTranslation : Closeable {
    fun preload(generation: CaptureGeneration)
    fun trim() {}
    fun translate(task: JSONObject, generation: CaptureGeneration, ticket: Long): PlamoResult
    fun benchmark(generation: CaptureGeneration = CaptureGeneration()) =
        translate(JSONObject().put("input", "でも、キミなら運命を変えられる…").put("dialogue", true), generation, 0)
}

internal class InferenceLost : Exception()

internal class InferenceRequest {
    @Volatile private var cancelled = false
    private var interrupt: (() -> Unit)? = null
    fun checkActive() {
        if (cancelled || Thread.currentThread().isInterrupted) throw CancellationException()
    }
    @Synchronized fun onCancel(action: () -> Unit) {
        checkActive()
        interrupt = action
    }
    @Synchronized fun cancel() {
        cancelled = true
        interrupt?.invoke()
    }
}

// The CPU decision belongs to the capture session and survives unbinding on trim.
internal class InferenceSession(accel: OnDeviceAccel) {
    private var automatic = accel == OnDeviceAccel.AUTO
    fun disableHtp() { automatic = false }
    fun run(request: InferenceRequest, disconnect: () -> Unit, infer: (Boolean) -> PlamoResult): PlamoResult {
        var retried = false
        while (true) {
            request.checkActive()
            try {
                val result = infer(automatic)
                if (result.backendLabel == "ARM64 CPU") automatic = false
                request.checkActive()
                if (result.cancelled) throw CancellationException()
                // A token limit is neither an accelerator failure nor a publishable reply.
                if (result.error == "truncated") throw TranslationError(Failure.Input)
                if (result.error.isEmpty() || result.error == "input") return result
                if (!automatic) throw TranslationError(Failure.Inference)
            } catch (_: InferenceLost) {
                disconnect()
            }
            automatic = false
            if (retried) throw TranslationError(Failure.Inference)
            retried = true
        }
    }
}

internal class OnDeviceTranslator(private val context: Context, accel: OnDeviceAccel) : LocalTranslation {
    private val manager = OnDeviceModelManager(context.filesDir)
    private val session = InferenceSession(accel)
    private var connection: PlamoConnection? = null
    private var closed = false

    override fun preload(generation: CaptureGeneration) {
        try {
            execute("", 512, generation, 0)
        } catch (e: CancellationException) {
            if (!generation.active) throw e // Memory pressure can defer the first load.
        } catch (e: TranslationError) {
            if (e.kind != Failure.Inference) throw e
        }
    }

    override fun translate(task: JSONObject, generation: CaptureGeneration, ticket: Long): PlamoResult {
        val history = if (task.optBoolean("dialogue")) minOf(4, task.optJSONArray("context")?.length() ?: 0) else 0
        val maxTokens = plamoMaxTokens(task)
        for (turns in history downTo 0) {
            val result = execute(Pfml3Prompt.format(task, turns), maxTokens, generation, ticket)
            if (result.error == "input") continue
            if (result.text.isBlank()) throw TranslationError(Failure.Protocol)
            return result
        }
        throw TranslationError(Failure.Input)
    }

    private fun execute(prompt: String, maxTokens: Int, generation: CaptureGeneration,
                        ticket: Long): PlamoResult = synchronized(engine) {
        if (closed || !generation.valid(ticket)) throw CancellationException()
        if (!onDeviceSupported(context)) throw TranslationError(Failure.OnDevice)
        val bytes = prompt.utf8()
        if (bytes.size > 128 * 1024) throw TranslationError(Failure.Input)
        val request = InferenceRequest()
        generation.local(ticket, request::cancel) {
            if (!manager.verifyInstalled(request::checkActive)) {
                ModelTransfer.modelDamaged()
                throw TranslationError(Failure.ModelDamaged)
            }
            session.run(request, { release(false) }) { automatic ->
                val service = connection ?: PlamoConnection(context).also { connection = it; users++ }
                service.infer(automatic, bytes, maxTokens, request)
            }
        }
    }

    private fun release(unload: Boolean) {
        val bound = connection ?: return
        connection = null
        users--
        if (!bound.release(unload)) session.disableHtp()
    }

    override fun trim() = synchronized(engine) { release(true) }

    override fun close() = synchronized(engine) {
        closed = true
        release(users == 1)
    }

    // Benchmark and overlay sessions share one large model, with independent cancellation lifetimes.
    companion object {
        private val engine = Any()
        private var users = 0
        fun deleteIfIdle(manager: OnDeviceModelManager) = synchronized(engine) {
            users == 0 && manager.deleteModel()
        }
    }
}
