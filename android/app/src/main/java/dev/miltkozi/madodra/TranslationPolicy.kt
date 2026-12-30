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
    private var retryAt = 0L
    private var delay = 0L

    fun reset() {
        kind = null
        failedInput = null
        retryAt = 0
        delay = 0
    }

    fun <T> run(input: List<String>?, action: () -> T): T {
        if (failedInput != null && failedInput != input) reset()
        val previous = kind
        if (previous != null && (previous.suspends || nowMs() < retryAt))
            throw TranslationError(previous, suppressedRequest = true)
        try {
            return action().also { reset() }
        } catch (e: TranslationError) {
            val failure = e.kind
            val specific = failure == Failure.Protocol || failure == Failure.Input
            val exhausted = failure == Failure.Protocol && previous == failure && input != null && failedInput == input
            delay = if (specific || delay == 0L) 2000L else minOf(delay * 2, 30000L)
            failedInput = if (specific) input else null
            retryAt = if (failure.suspends || failure == Failure.Input && input != null || exhausted)
                Long.MAX_VALUE else nowMs() + delay
            kind = failure
            throw e
        }
    }
}

// Enforce MobileLimits before retaining a reply or advancing to another paid request.
internal class Replies {
    private val values = mutableListOf<ByteArray>()
    private var remaining = 512 * 1024
    fun ensureRoom(count: Int) {
        // Every translation must contain at least one nonzero byte.
        if (remaining < count) throw TranslationError(Failure.Input)
    }
    fun add(text: String) {
        val bytes = text.utf8()
        if (bytes.size > 16 * 1024 || bytes.size > remaining) throw TranslationError(Failure.Input)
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
