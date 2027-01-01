package dev.miltkozi.madodra

import android.content.Context
import android.graphics.Bitmap
import android.os.Handler
import android.os.SystemClock
import java.util.concurrent.ExecutionException
import java.util.concurrent.FutureTask
import java.util.concurrent.ExecutorService
import java.util.concurrent.atomic.AtomicBoolean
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
    private val publisher: FramePublisher,
    private val jobs: ExecutorService
) {
    companion object {
        // Stop sharing even when the timed-out task never releases its input.
        fun finishIfTimedOut(error: Exception, finish: (String) -> Unit): Boolean {
            if (error !is java.util.concurrent.TimeoutException) return false
            finish("문자 인식 시간 초과 · 공유를 다시 시작하세요")
            return true
        }

        // A failed parser, patch allocation or ticket check must leave the
        // staged cache and native observation uncommitted.
        fun prepare(batch: org.json.JSONObject, render: (org.json.JSONArray) -> List<Caption>,
                    commit: () -> Unit): List<Caption> {
            val captions = if (batch.getBoolean("replace")) render(batch.getJSONArray("captions")) else emptyList()
            commit()
            return captions
        }
    }

    private val bitmapSlot = Semaphore(1)
    private val captures = bitmapPool()
    private val scaled = bitmapPool()
    private val stripPixels = PixelScratch()
    private val patchPixels = PixelScratch()
    private var ocr: OcrEngine? = null
    private val ocrStats = OcrStats()
    private val terminal = AtomicBoolean()
    private fun finish(message: String) {
        if (terminal.compareAndSet(false, true)) publisher.finish(message)
    }

    private fun suspendSession(kind: Failure) =
        finish(kind.description + " · 설정 확인 후 공유를 다시 시작하세요")

    private var translator: Translator? = null
    val available get() = bitmapSlot.availablePermits() > 0

    fun initialize(settings: Settings, generation: CaptureGeneration) {
        core.load(settings.glossary())
        translator = settings.backend(core, ::suspendSession)
        translator?.preload(generation)
        ocr = ocrStats.open(context, settings.selection, publisher::notifyFallback)
    }

    fun resetBuffers() {
        captures.discard()
        jobs.execute {
            scaled.discard()
            stripPixels.clear()
            patchPixels.clear()
        }
    }

    fun trim() { translator?.trim() }

    // Only the projection queue calls submit. Copy pixels before that queue resumes polling.
    fun submit(stream: FrameStream, decision: Decision, frame: Plane, now: Long): Boolean {
        val w = frame.w
        val h = frame.h
        return bitmapSlot.handoffTicket(stream.id, decision.ticket, {
            stream.started(decision, frame, now)
            frame.bitmap(decision.crop, captures)
        }, captures::release) { bitmap ->
            jobs.execute { Job(stream, decision, bitmap, w, h).process() }
        }
    }

    // Keep the bitmap slot until validation finishes. The projection looper
    // stays alive through drain, and never waits for the OCR worker.
    private fun commit(stream: FrameStream, ticket: Long, battle: Boolean, replace: Boolean,
                       verify: () -> Boolean): Long {
        val task = FutureTask {
            var revision = 0L
            val accepted = stream.id.commit(ticket, verify) {
                core.commit(ticket)
                if (replace) revision = stream.id.nextLayer()
            }
            if (accepted && battle) stream.refreshBattle()
            if (accepted) revision else null
        }
        if (!frames.post(task)) throw StaleTicket("Projection stopped")
        val accepted = try { task.get() } catch (e: ExecutionException) { throw e.cause ?: e }
        return accepted ?: throw StaleTicket("Screen changed")
    }

    private inner class Job(
        val stream: FrameStream, val decision: Decision, val bitmap: Bitmap, val w: Int, val h: Int
    ) {
        private val id = stream.id
        private val scan = stream.scan
        private val inPlace = stream.inPlace
        private val ticket = decision.ticket
        private val crop = decision.crop
        private val battle = decision.cropKind == CropKind.BATTLE
        private lateinit var batch: org.json.JSONObject
        private var batchAt = 0L
        private lateinit var lines: List<Line>
        private var partial: TranslationError? = null
        private var dueAt = -1L
        private var captions = emptyList<Caption>()
        private var revision = 0L

        fun process() {
            try {
                if (terminal.get() || !id.valid(ticket)) return
                val subtitle = recognize()
                if (!stage(subtitle)) return
                translate()
                publish()
            } catch (_: LinkageError) {
                finish(NATIVE_FAILURE)
            } catch (_: OcrInitException) {
                finish("문자 인식 초기화 실패 · 앱을 다시 설치하거나 재시작하세요")
            } catch (error: Exception) {
                failed(error)
            } finally {
                // A pending ML Kit task may outlive the service indefinitely.
                // Only the pool, bitmap and permit belong to its listener.
                captures.releaseWhenIdle(bitmap, ocr, bitmapSlot::release)
                if (!terminal.get()) stream.slotReleased()
            }
        }

        private fun recognize(): SubtitlePass? {
            val engine = requireNotNull(ocr)
            ocrStats.beginTicket()
            val subtitle = crop?.takeIf { decision.cropKind == CropKind.SUBTITLE }?.let {
                val (x, y, width, height) = decision.viewport
                nativeInference {
                    engine.recognizeSubtitle(bitmap, it, Box(x, y, width, height), decision.subtitlePill,
                        stripPixels, scaled) { id.valid(ticket) }
                }
            }
            lines = if (decision.reuseUi) emptyList() else subtitle?.lines ?: nativeInference {
                val recognized = engine.recognize(bitmap) { id.valid(ticket) }
                if (battle) recognized.restoreBattle(requireNotNull(crop))
                else recoverSecondLine(recognized, decision) { ink ->
                    if (id.valid(ticket)) engine.readStoryLine(bitmap, ink, scaled) { id.valid(ticket) } else emptyList()
                }
            }
            ocrStats.report(ticket)
            return subtitle
        }

        private fun stage(subtitle: SubtitlePass?): Boolean {
            if (!id.valid(ticket)) {
                trace.result(ticket, lines.size, null, SystemClock.elapsedRealtime(), subtitle)
                return false
            }
            batchAt = SystemClock.elapsedRealtime()
            batch = try {
                id.withTicket(ticket) { core.stageOcr(ticket, lines) }
            } catch (stale: StaleTicket) {
                // A stale refresh has already been retired by native. Do not
                // reset the observer that still owns the previous publication.
                if (scan || !decision.ui || battle) throw stale
                stream.failed(ticket)
                return false
            }
            val requests = batch.getJSONArray("requests")
            trace.result(ticket, lines.size, requests.length(), SystemClock.elapsedRealtime(),
                subtitle, batch.getBoolean("replace"), batch.getJSONArray("captions").length())
            return true
        }

        private fun verifyAndCommit() {
            // Battle batches stage a single band and never replace the whole layer.
            if (!battle && !decision.ui && !batch.getBoolean("replace")) return
            if (!id.valid(ticket)) throw StaleTicket("Ticket retired")
            val delay = batch.getLong("nextDueMs")
            dueAt = if (delay < 0) -1 else batchAt + delay
            captions = prepare(batch, { rows ->
                readCaptions(rows, bitmap, inPlace, !decision.ui, crop, w, h, decision.subtitlePill, patchPixels)
            }) { revision = commit(stream, ticket, battle, batch.getBoolean("replace")) { stream.verify(lines) } }
        }

        private fun translate() {
            val requests = batch.getJSONArray("requests")
            when {
                requests.length() == 0 -> verifyAndCommit()
                decision.ui -> {
                    if (scan) stream.watchScan(ticket, lines)
                    val identity = batch.getJSONArray("identity")
                    val sources = if (battle) requests.mapObjects { it.getString("input") }
                        else List(identity.length()) { identity.getString(it) }
                    var retryDelay: Long? = null
                    var attempted = false
                    partial = requireNotNull(translator).translateUi(requests, sources, id, ticket,
                        retry = { ms, sent -> retryDelay = ms; attempted = sent },
                        cacheCancelled = { core.cacheCancelledUi(ticket, it) }) { answers, status ->
                        batchAt = SystemClock.elapsedRealtime()
                        batch = id.withTicket(ticket) { core.completeUi(ticket, answers, status, retryDelay, attempted) }
                        verifyAndCommit()
                    }
                }
                else -> requireNotNull(translator).translateBatch(requests, id, ticket) { answers ->
                    batch = id.withTicket(ticket) { core.stageStory(ticket, answers) }
                    verifyAndCommit()
                }
            }
        }

        private fun publish() {
            if (decision.ui && !battle && !scan) stream.published(ticket, captions.size, dueAt)
            if (battle || (!scan && !batch.getBoolean("replace"))) {
                if (partial != null) publisher.failed(id, ticket, false, partial)
            } else if (batch.getBoolean("replace") || scan) {
                publisher.publish(id, ticket, revision, captions, w, h, scan, inPlace, partial)
            }
        }

        private fun failed(e: Exception) {
            if (e is TranslationError && e.kind.suspends) return suspendSession(e.kind)
            if (finishIfTimedOut(e, ::finish)) return
            if (!id.valid(ticket)) return
            if (!scan && e is DynamicDetectorCooldown) {
                // Retire just this job. With no selected ticket, retained frames
                // keep reaching native even when the producer is stationary.
                val deferred = runCatching {
                    id.withTicket(ticket) { core.deferOcr(ticket, e.delayMs) }
                }.getOrDefault(false)
                if (deferred) {
                    id.retire(ticket)
                    return
                }
            }
            runCatching { id.withTicket(ticket) { core.reset(ticket) } }
            // A band can disappear while other HUD elements remain valid.
            if (e is StaleTicket && decision.cropKind == CropKind.BATTLE) return
            val error = e as? TranslationError
            // Limit local OCR rechecks. FailureGate independently controls network eligibility.
            stream.failed(ticket)
            publisher.failed(id, ticket, scan, error)
        }
    }

    fun close() {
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
