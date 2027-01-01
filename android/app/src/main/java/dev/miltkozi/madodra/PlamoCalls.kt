package dev.miltkozi.madodra

import java.io.Closeable
import java.util.concurrent.CancellationException
import java.util.concurrent.ExecutionException
import java.util.concurrent.Executors
import java.util.concurrent.Future
import java.util.concurrent.TimeUnit
import java.util.concurrent.TimeoutException
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.concurrent.thread

internal const val PLAMO_LOAD_MS = 45_000L
internal const val PLAMO_INFER_MS = 25_000L
internal const val PLAMO_UNLOAD_MS = 5_000L
internal const val IPC_GRACE_MS = 2_000L

// One queue per client binding, and a separate, process-wide queue in :plamo.
// Binder and native calls need not cooperate with interrupt for the caller to return.
internal class PlamoCalls(private val onTimeout: () -> Unit = {}) : Closeable {
    private val worker = Executors.newSingleThreadExecutor { Thread(it, "plamo-call").apply { isDaemon = true } }

    fun <T> call(timeoutMs: Long, action: () -> T): T = await(worker.submit<T>(action), timeoutMs)

    fun <T> infer(request: InferenceRequest, service: IPlamoInference, timeoutMs: Long, action: (Long) -> T): T {
        val id = call(PLAMO_UNLOAD_MS + IPC_GRACE_MS) { service.beginRequest() }
        // Send the oneway transaction directly, even while the call queue is blocked in infer.
        request.onCancel { runCatching { service.cancel(id) } }
        return call(timeoutMs) {
            request.checkActive()
            action(id)
        }
    }

    private fun <T> await(pending: Future<T>, timeoutMs: Long): T = try {
        pending.get(timeoutMs, TimeUnit.MILLISECONDS)
    } catch (_: TimeoutException) {
        pending.cancel(true)
        onTimeout()
        throw InferenceLost()
    } catch (_: InterruptedException) {
        pending.cancel(true)
        Thread.currentThread().interrupt()
        throw CancellationException()
    } catch (failure: ExecutionException) {
        throw failure.cause ?: failure
    }

    // Queue before returning from onUnbind. A new service's first request will
    // run after this cleanup, never concurrently with a stale unload.
    fun unloadAsync(timeoutMs: Long, unload: () -> Unit) {
        val pending = worker.submit<Unit>(unload)
        thread(name = "plamo-cleanup", isDaemon = true) {
            try { await(pending, timeoutMs) } catch (_: InferenceLost) { /* watchdog already fired */ }
        }
    }

    override fun close() { worker.shutdownNow() }
}

internal class PlamoCleanup(
    private val calls: PlamoCalls, private val cancel: () -> Unit, private val unload: () -> Unit,
    private val timeoutMs: Long = PLAMO_UNLOAD_MS
) {
    private val retired = AtomicBoolean()
    fun checkBound() { check(!retired.get()) }

    // Both lifecycle callbacks may arrive. Cancellation only flips the native
    // atomic flag. Waiting for the model mutex belongs off the main thread.
    fun finish() {
        if (!retired.compareAndSet(false, true)) return
        try { cancel() } finally { calls.unloadAsync(timeoutMs, unload) }
    }
}
