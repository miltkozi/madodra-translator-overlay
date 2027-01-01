package dev.miltkozi.madodra

import okhttp3.Call
import okhttp3.Response
import java.util.concurrent.CancellationException

// Each restart gets a new instance. A cancelled generation can never become current again.
internal class CaptureGeneration {
    private val calls = mutableSetOf<Call>()
    private var cancelLocal: (() -> Unit)? = null
    private var trimming = false

    @Synchronized fun trimLocal() { trimming = true; cancelLocal?.invoke() }
    @Synchronized fun resumeLocal() { trimming = false }

    // Only a single local decode runs at once. Register before entering JNI,
    // so invalidation in the handoff window cannot be lost to a flag reset.
    fun <T> local(ticket: Long, cancel: () -> Unit, action: () -> T): T {
        withTicket(ticket) {
            if (trimming) throw CancellationException()
            check(cancelLocal == null)
            cancelLocal = cancel
        }
        return try {
            action().also { if (!valid(ticket)) throw CancellationException() }
        } finally {
            synchronized(this) { cancelLocal = null }
        }
    }
    @Volatile var active = true
        private set
    @Volatile var current = 0L
        private set
    // Projection queue writes, main reads. Clears retire all revisions up
    // to the last observed one, even when a draw is already queued.
    private var hudRevision = 0L
    private var hudVisible = false
    // Native HUD revision orders snapshots relative to each other. The
    // projection queue also stamps ordinary commits on this shared clock.
    private var layer = 0L
    private var hudLayer = 0L
    @Synchronized fun nextLayer(): Long = ++layer
    @Synchronized fun currentLayer(revision: Long) = active && layer == revision

    // Selecting a new job does not retire the previously committed layer.
    fun canPresent(ticket: Long, revision: Long) =
        if (revision == 0L) valid(ticket) else currentLayer(revision)

    @Synchronized fun selectHud(revision: Long, visible: Boolean): Boolean {
        if (!active || revision < hudRevision || (visible && revision == hudRevision)) return false
        hudRevision = revision
        hudVisible = visible
        hudLayer = nextLayer()
        return true
    }

    @Synchronized fun currentHud(revision: Long, visible: Boolean) =
        active && hudLayer == layer && hudRevision == revision && hudVisible == visible

    fun valid(ticket: Long) = active && current == ticket

    // Serialize the final validity check and native mutation against restart/stop.
    // Slow frame acquisition and network I/O must stay outside this monitor.
    @Synchronized fun <T> withTicket(ticket: Long, action: () -> T): T {
        if (!valid(ticket)) throw CancellationException()
        return action()
    }

    fun commit(ticket: Long, verify: () -> Boolean, publish: () -> Unit): Boolean {
        if (!valid(ticket) || !verify()) return false
        return synchronized(this) {
            if (!valid(ticket)) return false
            publish()
            true
        }
    }

    @Synchronized fun retire(ticket: Long) {
        if (ticket != 0L && current == ticket) select(0)
    }

    @Synchronized fun select(ticket: Long): Boolean {
        if (!active) return false
        if (current != ticket) {
            current = ticket
            cancelLocal?.invoke()
            calls.forEach { it.cancel() }
        }
        return true
    }

    @Synchronized fun invalidate() {
        active = false
        cancelLocal?.invoke()
        calls.forEach { it.cancel() }
    }

    fun <T> execute(ticket: Long, call: Call, read: (Response) -> T): T {
        synchronized(this) {
            if (!valid(ticket)) {
                call.cancel()
                throw CancellationException()
            }
            calls.add(call)
        }
        // Invalidation after registration also cancels an as-yet unexecuted OkHttp call.
        try {
            return call.execute().use(read)
        } finally {
            synchronized(this) { calls.remove(call) }
        }
    }
}

internal val Failure.localToLabel get() = this == Failure.Input || this == Failure.Protocol
internal val Failure.authoritative get() = suspends || this == Failure.RateLimit
internal val Failure.suspends get() = this == Failure.Auth || this == Failure.Quota || this == Failure.Endpoint ||
    this == Failure.OnDevice || this == Failure.ModelDamaged

/** One instance per provider configuration. The service runs batches serially on its worker. */
internal class FailureGate(private val nowMs: () -> Long = { System.nanoTime() / 1_000_000 }) {
    private var kind: Failure? = null
    private var failedInput: List<String>? = null
    private var failedItem: String? = null
    private var retryAt = 0L
    private var delay = 0L

    private data class Blocked(val failure: Failure, val until: Long)
    private var screen: List<String>? = null
    private val labels = mutableMapOf<String, Blocked>()

    // Only the serial batch owner reads or writes this map. HTTP workers
    // receive an immutable snapshot of the ineligible indices.
    fun blocked(identity: List<String>, inputs: List<String>): Map<Int, Failure> {
        if (screen != identity) {
            labels.clear()
            screen = identity.toList()
        }
        val now = nowMs()
        return buildMap {
            inputs.forEachIndexed { i, input ->
                labels[input]?.let { if (now < it.until) put(i, it.failure) }
            }
        }
    }

    // Only a provider-wide cooldown delays every pending label. Isolated
    // protocol failures keep their own clocks; permanent failures never wake.
    fun providerDelay(): Long = if (retryAt == Long.MAX_VALUE) 0 else (retryAt - nowMs()).coerceIn(1L, 30000L)

    fun retryDelay(inputs: List<String>, batch: UiReplies): Long {
        val now = nowMs()
        // Zero parks untranslated UI rows and HUD bands indefinitely.
        if (batch.budgetFull || batch.localDeferred) return 900L
        return inputs.mapNotNull { labels[it]?.until }.filter { it != Long.MAX_VALUE }
            .minOrNull()?.let { (it - now).coerceAtLeast(1L) } ?: 0L
    }

    fun record(inputs: List<String>, batch: UiReplies) {
        for (reply in batch.values) labels.remove(inputs[reply.index])
        for ((index, failure) in batch.rejected) {
            val key = inputs[index]
            val permanent = failure == Failure.Input || labels[key]?.failure == Failure.Protocol
            labels[key] = Blocked(failure, if (permanent) Long.MAX_VALUE else nowMs() + 2000)
        }
    }

    fun reset() {
        labels.clear()
        screen = null
        resetProvider()
    }

    private fun resetProvider() {
        kind = null
        failedInput = null
        failedItem = null
        retryAt = 0
        delay = 0
    }

    fun <T> run(input: List<String>?, pending: Collection<String>? = null, action: () -> T): T {
        // A partial retry can shrink the pending set without changing OCR identity.
        if (failedInput != null && (failedInput != input ||
                failedItem != null && pending != null && failedItem !in pending)) resetProvider()
        val previous = kind
        if (previous != null && (previous.suspends || nowMs() < retryAt))
            throw TranslationError(previous, suppressedRequest = true)
        try {
            return action().also { resetProvider() }
        } catch (e: TranslationError) {
            val failure = e.kind
            val specific = failure == Failure.Protocol || failure == Failure.Input
            val exhausted = failure == Failure.Protocol && previous == failure &&
                input != null && failedInput == input && failedItem == e.failedItem
            delay = if (specific || delay == 0L) 2000L else minOf(delay * 2, 30000L)
            failedInput = if (specific) input else null
            failedItem = if (specific) e.failedItem else null
            retryAt = if (failure.suspends || failure == Failure.Input && input != null || exhausted)
                Long.MAX_VALUE else nowMs() + delay
            kind = failure
            throw e
        }
    }
}

internal data class IndexedReply(val index: Int, val bytes: ByteArray)
internal enum class UiStatus(val id: Int) { COMPLETE(JniSchema.COMPLETE), PARTIAL(JniSchema.PARTIAL) }

internal const val REPLY_LIMIT = 16 * 1024
internal const val BATCH_LIMIT = 512 * 1024

// Each worker claims one task at a time. A claim owns a full reply reservation
// until its result is charged. Only the serial caller touches FailureGate.
internal class UiReplies(private val inputs: List<String>, private val blocked: Map<Int, Failure> = emptyMap()) {
    val rejected = mutableMapOf<Int, Failure>()
    val withheld get() = blocked.entries.firstOrNull()?.let { (index, error) ->
        TranslationError(error, suppressedRequest = true, failedItem = inputs[index])
    }
    private var next = 0
    private var available = BATCH_LIMIT
    private var reserved = 0
    private var failedIndex = Int.MAX_VALUE
    var budgetFull = false
        private set
    var localDeferred = false
        private set
    var failure: TranslationError? = null
        private set
    val values = mutableListOf<IndexedReply>()

    @Synchronized fun deferLocal() {
        reserved -= REPLY_LIMIT
        localDeferred = true
    }

    @Synchronized fun claim(): Int? {
        if (failure?.kind?.localToLabel == false) return null
        while (next in blocked) next++
        if (next == inputs.size) return null
        if (available - reserved < REPLY_LIMIT) {
            // The last outstanding worker can continue once actual sizes are known.
            // No request was made for this label. The cached prefix frees
            // space on the next scan, so there is no input error to gate.
            if (reserved == 0) budgetFull = true
            return null
        }
        reserved += REPLY_LIMIT
        return next++
    }

    @Synchronized fun finish(i: Int, reply: ByteArray?, error: Failure? = null) {
        reserved -= REPLY_LIMIT
        when {
            error != null -> reject(i, error)
            reply == null || reply.isEmpty() || reply.size > REPLY_LIMIT -> reject(i, Failure.Input)
            else -> {
                available -= reply.size
                values.add(IndexedReply(i, reply))
            }
        }
    }

    private fun reject(index: Int, kind: Failure) {
        if (kind.localToLabel) rejected[index] = kind
        fun rank(f: Failure) = when {
            f.suspends -> 4
            f == Failure.RateLimit -> 3
            f.localToLabel -> 1
            else -> 2
        }
        val previous = failure?.kind
        if (previous == null || rank(kind) > rank(previous) ||
            rank(kind) == rank(previous) && index < failedIndex) {
            failure = TranslationError(kind, failedItem = inputs[index])
            failedIndex = index
        }
    }
}

// Enforce MobileLimits before retaining a reply or advancing to another paid request.
internal class Replies {
    private val values = mutableListOf<ByteArray>()
    private var remaining = BATCH_LIMIT
    fun ensureRoom(count: Int) {
        // Every translation must contain at least one nonzero byte.
        if (remaining < count) throw TranslationError(Failure.Input)
    }
    fun add(text: String) {
        val bytes = text.utf8()
        if (bytes.size > REPLY_LIMIT || bytes.size > remaining) throw TranslationError(Failure.Input)
        remaining -= bytes.size
        values.add(bytes)
    }
    fun array() = values.toTypedArray()
}

internal fun decodeFailure(id: Int): Failure = when (id) {
    JniSchema.HTTP_AUTH -> Failure.Auth
    JniSchema.HTTP_QUOTA -> Failure.Quota
    JniSchema.HTTP_ENDPOINT -> Failure.Endpoint
    JniSchema.HTTP_RATE_LIMIT -> Failure.RateLimit
    JniSchema.HTTP_TRANSIENT -> Failure.Network
    JniSchema.HTTP_PROTOCOL -> Failure.Protocol
    JniSchema.HTTP_INPUT -> Failure.Input
    else -> throw CoreProtocolError("Unknown translation failure")
}

internal fun classify(provider: Provider, status: Int, text: String): Failure =
    MobileCore.classify(provider, status, text.utf8())
