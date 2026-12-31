package dev.miltkozi.madodra

import android.content.Context
import android.graphics.Bitmap
import android.os.Handler
import android.os.SystemClock
import java.util.concurrent.ExecutionException
import java.util.concurrent.FutureTask
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.Semaphore

internal const val NATIVE_FAILURE = "네이티브 모듈 오류 · 앱을 다시 설치하거나 재시작하세요"

internal fun List<Line>.restoreBattle(crop: Box) = map { it.copy(x = it.x + crop.x, y = it.y + crop.y) }

internal inline fun <T> nativeInference(action: () -> T): T = try {
    action()
} catch (failure: LinkageError) {
    throw OcrInitException(failure)
}

/** Owns the serial worker and the single capture permit through validation and ML Kit idle. */
internal class FrameJobRunner(
    private val context: Context,
    private val frames: Handler,
    private val core: MobileCore,
    private val trace: CaptureTrace,
    private val publisher: FramePublisher
) {
    private val jobs = Executors.newSingleThreadExecutor()
    private val bitmapSlot = Semaphore(1)
    private val captures = bitmapPool()
    private val scaled = bitmapPool()
    private val stripPixels = PixelScratch()
    private val patchPixels = PixelScratch()
    private var ocr: OcrEngine? = null
    private val ocrStats = OcrStats()
    // Worker-only guard for frames queued before main processes the terminal failure.
    private var ocrStartupFailed = false
    private var translator: Translator? = null
    val available get() = bitmapSlot.availablePermits() > 0

    fun initialize(settings: Settings) {
        core.load(settings.glossary())
        translator = settings.backend(core)
        ocr = ocrStats.open(context, settings.ocrEngine, settings.ocrAccelerator, publisher::notifyFallback)
    }

    fun resetBuffers() {
        captures.discard()
        jobs.execute {
            scaled.discard()
            stripPixels.clear()
            patchPixels.clear()
        }
    }

    // Only the projection queue calls submit. Copy pixels before that queue resumes polling.
    fun submit(stream: FrameStream, decision: Decision, frame: Plane, now: Long): Boolean {
        val w = frame.w
        val h = frame.h
        return bitmapSlot.handoffTicket(stream.id, decision.ticket, {
            stream.started(decision, frame, now)
            frame.bitmap(decision.crop, captures)
        }, captures::release) { bitmap ->
            jobs.execute { process(stream, decision, bitmap, w, h) }
        }
    }

    // Keep the bitmap slot until validation finishes. The projection looper
    // stays alive through drain, and never waits for the OCR worker.
    private fun commit(stream: FrameStream, ticket: Long, battle: Boolean, verify: () -> Boolean) {
        val task = FutureTask {
            val accepted = stream.id.commit(ticket, verify) { core.commit(ticket) }
            if (accepted && battle) stream.refreshBattle()
            accepted
        }
        if (!frames.post(task)) throw StaleTicket("Projection stopped")
        val accepted = try { task.get() } catch (e: ExecutionException) { throw e.cause ?: e }
        if (!accepted) throw StaleTicket("Screen changed")
    }

    private fun process(stream: FrameStream, decision: Decision, bitmap: Bitmap, w: Int, h: Int) {
        val id = stream.id
        val scan = stream.scan
        val inPlace = stream.inPlace
        val ticket = decision.ticket
        try {
            if (ocrStartupFailed || !id.valid(ticket)) return
            val crop = decision.crop
            val engine = requireNotNull(ocr)
            ocrStats.beginTicket()
            val battle = decision.cropKind == CropKind.BATTLE
            val subtitle = crop?.takeIf { decision.cropKind == CropKind.SUBTITLE }?.let {
                val (x, y, width, height) = decision.viewport
                nativeInference {
                    engine.recognizeSubtitle(bitmap, it, Box(x, y, width, height), decision.subtitlePill,
                        stripPixels, scaled) { id.valid(ticket) }
                }
            }
            val lines = subtitle?.lines ?: nativeInference {
                val recognized = engine.recognize(bitmap) { id.valid(ticket) }
                if (battle) recognized.restoreBattle(requireNotNull(crop))
                else recoverSecondLine(recognized, decision) { ink ->
                    if (id.valid(ticket)) engine.readStoryLine(bitmap, ink, scaled) else emptyList()
                }
            }
            ocrStats.report(ticket)
            if (!id.valid(ticket)) {
                trace.result(ticket, lines.size, null, SystemClock.elapsedRealtime(), subtitle)
                return
            }
            var batchAt = SystemClock.elapsedRealtime()
            var batch = id.withTicket(ticket) { core.stageOcr(ticket, lines) }
            var partial: TranslationError? = null
            var dueAt = -1L
            fun accept() {
                // Battle batches stage a single band and never replace the whole layer.
                if (!battle && !batch.getBoolean("replace")) return
                if (!id.valid(ticket)) throw StaleTicket("Ticket retired")
                val delay = batch.getLong("nextDueMs")
                dueAt = if (delay < 0) -1 else batchAt + delay
                commit(stream, ticket, battle) { stream.verify(lines) }
            }
            val requests = batch.getJSONArray("requests")
            trace.result(ticket, lines.size, requests.length(), SystemClock.elapsedRealtime(),
                subtitle, batch.getBoolean("replace"), batch.getJSONArray("captions").length())
            when {
                requests.length() == 0 -> accept()
                decision.ui -> {
                    val identity = batch.getJSONArray("identity")
                    val sources = if (battle) requests.mapObjects { it.getString("input") }
                        else List(identity.length()) { identity.getString(it) }
                    partial = requireNotNull(translator).translateUi(requests,
                        sources, id, ticket) { answers, status ->
                        batchAt = SystemClock.elapsedRealtime()
                        batch = id.withTicket(ticket) { core.completeUi(ticket, answers, status) }
                        accept()
                    }
                }
                else -> requireNotNull(translator).translateBatch(requests, id, ticket) { answers ->
                    batch = id.withTicket(ticket) { core.stageStory(ticket, answers) }
                    accept()
                }
            }
            if (battle) {
                if (partial != null) publisher.failed(id, ticket, false, partial)
            } else if (batch.getBoolean("replace") || scan) {
                val captions = readCaptions(batch.getJSONArray("captions"), bitmap, inPlace, !decision.ui,
                    crop, w, h, decision.subtitlePill, patchPixels)
                if (decision.ui && !scan) stream.published(ticket, captions.size, dueAt)
                publisher.publish(id, ticket, captions, w, h, scan, inPlace, partial)
            }
        } catch (_: LinkageError) {
            ocrStartupFailed = true
            publisher.finish(NATIVE_FAILURE)
        } catch (_: OcrInitException) {
            ocrStartupFailed = true
            publisher.finish("문자 인식 초기화 실패 · 앱을 다시 설치하거나 재시작하세요")
        } catch (e: Exception) {
            if (e is java.util.concurrent.TimeoutException) {
                publisher.finish("문자 인식 시간 초과 · 공유를 다시 시작하세요")
                return
            }
            if (!id.valid(ticket)) return
            runCatching { id.withTicket(ticket) { core.reset(ticket) } }
            // A band can disappear while other HUD elements remain valid.
            if (e is StaleTicket && decision.cropKind == CropKind.BATTLE) return
            val error = e as? TranslationError
            // Limit local OCR rechecks. FailureGate independently controls network eligibility.
            stream.failed(ticket)
            publisher.failed(id, ticket, scan, error)
        } finally {
            val slot = bitmapSlot
            captures.releaseWhenIdle(bitmap, ocr) {
                slot.release()
                stream.slotReleased()
            }
        }
    }

    // Called from the tail of the projection queue after its last producer.
    fun drain(afterClose: () -> Unit) = jobs.drainWorker(afterClose) {
        releaseAll(captures::discard, scaled::discard, stripPixels::clear, patchPixels::clear,
            { translator?.close() }, { closeDrainedWorker(core, ocr) })
    }
}

internal fun ExecutorService.drainWorker(afterClose: () -> Unit = {}, close: () -> Unit) {
    try {
        execute { try { close() } finally { afterClose() } }
    } finally {
        shutdown()
    }
}

// Selecting a ticket cancels the previous worker's calls. Only the owner of
// the bitmap slot may do that. Explicit clears are processed before dispatch.
internal fun <T : Any> Semaphore.handoffTicket(
    id: CaptureGeneration, ticket: Long,
    create: () -> T, dispose: (T) -> Unit, submit: (T) -> Unit
): Boolean = handoff({ if (id.select(ticket)) create() else null }, dispose, submit)

internal fun <T : Any> Semaphore.handoff(
    create: () -> T?, dispose: (T) -> Unit, submit: (T) -> Unit
): Boolean {
    if (!tryAcquire()) return false
    var resource: T? = null
    var submitted = false
    try {
        resource = create() ?: return false
        submit(resource)
        submitted = true
        return true
    } finally {
        if (!submitted) try { resource?.let(dispose) } finally { release() }
    }
}
