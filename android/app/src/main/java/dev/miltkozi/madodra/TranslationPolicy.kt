package dev.miltkozi.madodra

import okhttp3.Call
import okhttp3.Response
import org.json.JSONObject
import java.util.concurrent.CancellationException

// Each restart gets a new instance. A cancelled generation can never become current again.
internal class CaptureGeneration {
    private val calls = mutableSetOf<Call>()
    @Volatile var active = true
        private set
    @Volatile var current = 0L
        private set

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

    @Synchronized fun select(ticket: Long): Boolean {
        if (!active) return false
        if (current != ticket) {
            current = ticket
            calls.forEach { it.cancel() }
        }
        return true
    }

    @Synchronized fun invalidate() {
        active = false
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

internal val Failure.suspends get() = this == Failure.Auth || this == Failure.Quota || this == Failure.Endpoint

/** One instance per provider configuration. The service runs batches serially on its worker. */
internal class FailureGate(private val nowMs: () -> Long = { System.nanoTime() / 1_000_000 }) {
    private var kind: Failure? = null
    private var failedInput: List<String>? = null
    private var failedItem: String? = null
    private var retryAt = 0L
    private var delay = 0L

    fun reset() {
        kind = null
        failedInput = null
        failedItem = null
        retryAt = 0
        delay = 0
    }

    fun <T> run(input: List<String>?, pending: Collection<String>? = null, action: () -> T): T {
        // A partial retry can shrink the pending set without changing OCR identity.
        if (failedInput != null && (failedInput != input ||
                failedItem != null && pending != null && failedItem !in pending)) reset()
        val previous = kind
        if (previous != null && (previous.suspends || nowMs() < retryAt))
            throw TranslationError(previous, suppressedRequest = true)
        try {
            return action().also { reset() }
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
internal class UiReplies(private val inputs: List<String>) {
    private var next = 0
    private var available = BATCH_LIMIT
    private var reserved = 0
    private var failedIndex = Int.MAX_VALUE
    var budgetFull = false
        private set
    var failure: TranslationError? = null
        private set
    val values = mutableListOf<IndexedReply>()

    @Synchronized fun claim(): Int? {
        if (failure != null || next == inputs.size) return null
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
        fun rank(f: Failure) = when {
            f.suspends -> 3
            f == Failure.Input || f == Failure.Protocol -> 2
            else -> 1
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

private fun googleReason(value: Any?): Failure? = when (value) {
    "rateLimitExceeded", "userRateLimitExceeded", "Rate Limit Exceeded", "User Rate Limit Exceeded",
    "RATE_LIMIT_EXCEEDED", "USER_RATE_LIMIT_EXCEEDED" -> Failure.RateLimit
    "dailyLimitExceeded", "quotaExceeded", "billingNotEnabled", "Daily Limit Exceeded", "Quota Exceeded",
    "Billing Not Enabled", "DAILY_LIMIT_EXCEEDED", "QUOTA_EXCEEDED", "BILLING_NOT_ENABLED",
    "RESOURCE_EXHAUSTED" -> Failure.Quota
    "keyInvalid", "API_KEY_INVALID", "forbidden", "accessNotConfigured", "badRequest", "SERVICE_DISABLED" -> Failure.Auth
    else -> null
}

private fun googleFailure(error: JSONObject): Failure {
    for (field in listOf("errors", "details")) {
        val entries = error.optJSONArray(field) ?: continue
        for (i in 0 until entries.length()) {
            googleReason(entries.optJSONObject(i)?.opt("reason"))?.let { return it }
        }
    }
    return googleReason(error.opt("message")) ?: googleReason(error.opt("status")) ?: Failure.Auth
}

private val pfnTextField = Regex("""messages\[[0-9]+\]\.content|chat_template_kwargs\.glossary\[[0-9]+\]\.(source|target)""")

internal fun classify(provider: Provider, status: Int, text: String): Failure {
    if (provider == Provider.PFN_PLAMO && status == 422) return Failure.Input
    if (status in listOf(400, 401, 403)) {
        val error = runCatching { JSONObject(text).optJSONObject("error") }.getOrNull()
        if (provider == Provider.PFN_PLAMO && status == 400) {
            // Incompatible models and templates also return 400. Suspend unless the server
            // specifically identifies a variable text field or an input length error.
            val param = error?.opt("param") as? String
            return if (error?.opt("code") == "context_length_exceeded" || param != null && pfnTextField.matches(param))
                Failure.Input else Failure.Endpoint
        }
        if (provider == Provider.GOOGLE) return error?.let(::googleFailure) ?: Failure.Auth
        if (provider == Provider.AZURE) {
            // optInt silently accepts quoted codes and truncates fractional numbers.
            val number = error?.opt("code") as? Number
            val code = number?.toLong()?.takeIf { number.toDouble() == it.toDouble() }
            return when (code) {
                in 403001L..403003L -> Failure.Quota
                in 429000L..429002L -> Failure.RateLimit
                401000L, 401001L, 401015L, 403000L -> Failure.Auth
                else -> if (status == 400) Failure.Input else Failure.Auth
            }
        }
    }
    return when (status) {
        401, 403 -> Failure.Auth
        402, 456 -> Failure.Quota
        404 -> Failure.Endpoint
        429 -> Failure.RateLimit
        400, 413 -> Failure.Input
        in 500..599 -> Failure.Network
        else -> Failure.Protocol
    }
}
