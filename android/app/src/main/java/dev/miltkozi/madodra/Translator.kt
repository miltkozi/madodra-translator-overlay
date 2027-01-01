package dev.miltkozi.madodra

import okhttp3.Call
import okhttp3.Connection
import okhttp3.ConnectionPool
import okhttp3.EventListener
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import okhttp3.Response
import org.json.JSONArray
import org.json.JSONObject
import java.io.Closeable
import java.io.IOException
import java.util.concurrent.Executors
import java.util.concurrent.ExecutionException
import java.io.InterruptedIOException
import java.net.InetSocketAddress
import java.net.ProtocolException
import java.net.Proxy
import java.nio.charset.CharacterCodingException
import java.util.concurrent.TimeUnit
import java.util.concurrent.CancellationException

enum class Provider(val key: String, val title: String, val defaultUrl: String, val defaultModel: String = "") {
    PLAMO("remote_plamo", "원격 PLaMo-3 서버", "http://127.0.0.1:18082", "plamo-3-translate"),
    PFN_PLAMO("pfn_plamo", "PFN PLaMo API", "https://api.platform.preferredai.jp/v1/chat/completions",
        "plamo-3.0-translate-trial"),
    OPENAI("openai_compat", "OpenAI 호환 API", "https://openrouter.ai/api/v1", "qwen/qwen3-30b-a3b-instruct-2507"),
    AZURE("azure_translator", "Azure AI Translator", "https://api.cognitive.microsofttranslator.com"),
    GOOGLE("google_translate", "Google Cloud Translation", "https://translation.googleapis.com"),
    DEEPL("deepl", "DeepL API", "https://api-free.deepl.com"),
    ON_DEVICE("on_device", "온디바이스 PLaMo-3 0.8B (오프라인)", "")
}
const val DEEPL_PRO = "https://api.deepl.com"
data class Configuration(val provider: Provider, val url: String = provider.defaultUrl,
                         val model: String = provider.defaultModel, val region: String = "",
                         val accel: OnDeviceAccel = OnDeviceAccel.AUTO)
data class Endpoint(val origin: String, val chat: String, val probe: String, val needsKey: Boolean,
                    val models: String = "")

enum class Failure(val description: String) {
    Auth("인증 키 또는 리전을 확인하세요"), Quota("할당량 소진 · 번역 중지"),
    RateLimit("요청 한도 초과"), Input("입력 형식 또는 길이 오류"),
    Endpoint("서버 주소 또는 모델 경로 확인"), Protocol("서버 응답 형식 오류"), Network("서버 연결 실패"),
    BatchLimit("일부 항목은 다음 스캔에서 번역합니다"),
    Inference("온디바이스 번역을 다시 시도합니다"),
    ModelDamaged("모델이 없거나 손상되었습니다. 설정에서 모델을 다시 다운로드하세요"),
    OnDevice("온디바이스 모델 설치와 ARM64 기기 지원 여부를 확인하세요")
}
class TranslationError(val kind: Failure, val suppressedRequest: Boolean = false,
                       internal val failedItem: String? = null) : Exception(kind.description)
private fun fail(kind: Failure): Nothing = throw TranslationError(kind)

fun String.utf8(): ByteArray {
    require('\u0000' !in this)
    return encodeToByteArray(throwOnInvalidSequence = true)
}
fun ByteArray.strictText(): String = decodeToString(throwOnInvalidSequence = true).also { require('\u0000' !in it) }
inline fun <T> JSONArray.mapObjects(transform: (JSONObject) -> T) = List(length()) { transform(getJSONObject(it)) }

// Per call, including probes. OkHttp fires responseHeadersStart before the
// blocking read, even when a peer has silently closed the idle connection.
private class Exchange : EventListener() {
    private var connecting = false
    private var reused = false
    private var requestStarted = false
    private var headers = false

    override fun connectStart(call: Call, inetSocketAddress: InetSocketAddress, proxy: Proxy) {
        connecting = true
    }

    override fun connectionAcquired(call: Call, connection: Connection) {
        reused = !connecting
    }

    override fun requestHeadersStart(call: Call) {
        requestStarted = true
    }

    override fun responseHeadersEnd(call: Call, response: Response) {
        headers = true
    }

    // A missing response doesn't tell us whether the provider billed a POST.
    fun canRetry(call: Call, error: IOException) = reused && !headers &&
        (call.request().method == "GET" || !requestStarted) && !call.isCanceled() &&
        error !is InterruptedIOException && error !is ProtocolException
}

class Translator internal constructor(
    private val config: Configuration, private val ep: Endpoint, private val key: String,
    private val gate: FailureGate = FailureGate(), private val probeMs: Long = 6000L,
    private val parallelism: Int = 3,
    private val local: LocalTranslation? = null,
    private val suspendSession: (Failure) -> Unit = {}
) : Closeable {
    private val http = Executors.newFixedThreadPool(parallelism.also { require(it in 2..4) }) {
        Thread(it, "ui-translation")
    }

    // Called from the tail of the serial OCR queue, after the last batch joins.
    override fun close() {
        local?.close()
        http.shutdown()
        if (!http.awaitTermination(35, TimeUnit.SECONDS)) http.shutdownNow()
        client.connectionPool.evictAll()
    }

    private val provider = config.provider
    private val client = OkHttpClient.Builder().followRedirects(false).followSslRedirects(false)
        .retryOnConnectionFailure(false).proxy(Proxy.NO_PROXY)
        .connectionPool(ConnectionPool(5, 30, TimeUnit.SECONDS))
        .eventListenerFactory { it.request().tag(Exchange::class.java) ?: EventListener.NONE }
        .addNetworkInterceptor { chain ->
            val response = chain.proceed(chain.request())
            // OkHttp otherwise replays 503 + Retry-After: 0 even with connection retries off.
            if (response.code == 503) response.newBuilder().removeHeader("Retry-After").build() else response
        }
        .connectTimeout(5, TimeUnit.SECONDS).build()

    init {
        require((provider == Provider.ON_DEVICE) == (local != null))
        if (ep.needsKey && key.isBlank()) fail(Failure.Auth)
    }

    internal fun preload(generation: CaptureGeneration) { local?.preload(generation) }
    internal fun trim() { local?.trim() }

    private fun request(
        spec: ProviderRequest, generation: CaptureGeneration, ticket: Long, deadline: Long? = null
    ): ByteArray? {
        val builder = Request.Builder().url(ep.origin + spec.path)
        when (provider) {
            Provider.GOOGLE -> builder.header("X-Goog-Api-Key", key)
            Provider.AZURE -> {
                builder.header("Ocp-Apim-Subscription-Key", key)
                if (config.region.isNotEmpty()) builder.header("Ocp-Apim-Subscription-Region", config.region)
            }
            Provider.DEEPL -> builder.header("Authorization", "DeepL-Auth-Key $key")
            else -> if (key.isNotEmpty()) builder.header("Authorization", "Bearer $key")
        }
        if (spec.method == "POST") builder.post(spec.body.toRequestBody(spec.type.toMediaType()))
        if (provider == Provider.PLAMO) builder.header("Connection", "close")
        return execute(builder, generation, ticket, deadline) { response ->
            if (spec.fallbackOn404 && response.code == 404) return@execute null
            if (!response.isSuccessful) {
                // An interrupted or oversized error body must preserve the known status.
                val detail = if (MobileCore.usesDetail(provider, response.code)) try {
                    response.bounded(JniSchema.HTTP_DETAIL_LIMIT)
                } catch (_: IOException) { null } else null
                fail(MobileCore.classify(provider, response.code, detail ?: ByteArray(0)))
            }
            response.bounded(JniSchema.HTTP_SUCCESS_LIMIT) ?: fail(Failure.Protocol)
        }
    }

    private fun Response.bounded(limit: Int): ByteArray? {
        val value = body ?: return null
        if (value.contentLength() > limit || value.source().request(limit + 1L)) return null
        return value.source().readByteArray()
    }

    private fun execute(builder: Request.Builder, generation: CaptureGeneration, ticket: Long,
                        deadline: Long?, read: (Response) -> ByteArray?): ByteArray? {
        val end = deadline ?: (System.nanoTime() + TimeUnit.SECONDS.toNanos(30))
        fun newCall(exchange: Exchange?): Call {
            val call = client.newCall(builder.tag(Exchange::class.java, exchange).build())
            val remaining = end - System.nanoTime()
            if (remaining <= 0) fail(Failure.Network)
            call.timeout().timeout(remaining, TimeUnit.NANOSECONDS)
            return call
        }
        val exchange = if (provider == Provider.PLAMO) null else Exchange()
        val first = newCall(exchange)
        return try {
            generation.execute(ticket, first, read)
        } catch (error: IOException) {
            if (exchange?.canRetry(first, error) != true || !generation.valid(ticket)) throw error
            generation.execute(ticket, newCall(null), read)
        }
    }

    private fun <T> checked(action: () -> T): T = try {
        action()
    } catch (e: CancellationException) {
        throw e
    } catch (e: TranslationError) {
        throw e
    } catch (_: CharacterCodingException) {
        fail(Failure.Protocol)
    } catch (_: IOException) {
        fail(Failure.Network)
    } catch (_: Exception) {
        fail(Failure.Protocol)
    }

    private fun translateOne(task: JSONObject, generation: CaptureGeneration, ticket: Long): ByteArray {
        return try {
            if (local != null) return local.translate(task, generation, ticket).text.utf8()
            val spec = MobileCore.translation(config, ep, task)
            MobileCore.parse(provider, ep, requireNotNull(request(spec, generation, ticket)))
        } catch (error: TranslationError) {
            // Notify the session immediately, before waiting for sibling HTTP calls.
            if (error.kind.suspends) suspendSession(error.kind)
            throw error
        }
    }

    internal fun translateUi(
        requests: JSONArray, identity: List<String>, generation: CaptureGeneration, ticket: Long,
        retry: (delayMs: Long, attempted: Boolean) -> Unit = { _, _ -> },
        cacheCancelled: (List<IndexedReply>) -> Unit = {},
        publish: (List<IndexedReply>, UiStatus) -> Unit
    ): TranslationError? {
        val tasks = requests.mapObjects { it }
        val inputs = tasks.mapIndexed { i, task ->
            require(task.get("index") == i)
            task.getString("input")
        }
        val batch = UiReplies(inputs, gate.blocked(identity, inputs))
        fun worker() {
            while (generation.valid(ticket)) {
                val index = batch.claim() ?: return
                try {
                    val bytes = checked {
                        translateOne(tasks[index], generation, ticket)
                    }
                    batch.finish(index, bytes)
                } catch (e: TranslationError) {
                    batch.finish(index, null, e.kind)
                } catch (_: CancellationException) {
                    // Memory pressure can interrupt local work without retiring the frame.
                    if (local != null && generation.valid(ticket)) batch.deferLocal()
                    return
                }
            }
        }
        var drained = false
        var stale = false
        fun publishBatch(status: UiStatus) {
            try {
                publish(batch.values, status)
            } catch (e: StaleTicket) {
                // Final verification can reject a scan before Kotlin retires its ticket.
                stale = true
                throw e
            }
        }
        try {
            gate.run(identity, inputs) {
                val workers = List(minOf(if (local != null) 1 else parallelism, inputs.size)) { http.submit(::worker) }
                var thrown: Throwable? = null
                for (future in workers) {
                    try { future.get() } catch (e: ExecutionException) { thrown = e.cause ?: e }
                }
                val failure = batch.failure
                // A provider suspension applies to the configuration even when
                // the frame became stale while the other workers drained.
                gate.record(inputs, batch)
                drained = true
                if (failure?.kind?.authoritative == true) throw failure
                thrown?.let { throw it }
                if (!generation.valid(ticket)) throw CancellationException()
                if (failure != null && !failure.kind.localToLabel) throw failure
                if (batch.values.size < inputs.size) retry(gate.retryDelay(inputs, batch), batch.failure != null)
                publishBatch(if (batch.values.size < inputs.size) UiStatus.PARTIAL else UiStatus.COMPLETE)
            }
            return if (batch.budgetFull) TranslationError(Failure.BatchLimit) else batch.failure ?: batch.withheld
        } catch (e: TranslationError) {
            // A terminal failure never enters frame staging or verification.
            if (e.kind.suspends) throw e
            if (!generation.valid(ticket)) {
                if (e.kind.authoritative) throw e
                throw CancellationException()
            }
            // FailureGate has already recorded the batch. A stale publication
            // cannot undo it. Suppressed batches have no fresh replies.
            retry(gate.providerDelay(), !e.suppressedRequest && batch.failure != null)
            publishBatch(UiStatus.PARTIAL)
            return e
        } finally {
            // The projection can retire a ticket while workers drain or just
            // before publication. Never stage a retired batch or reset the gate.
            if (drained && (stale || !generation.valid(ticket)) && batch.values.isNotEmpty()) {
                val completed = batch.values.filter { it.bytes.strictText().isNotBlank() }
                if (completed.isNotEmpty()) cacheCancelled(completed)
            }
        }
    }

    internal fun translateBatch(
        requests: JSONArray, generation: CaptureGeneration, ticket: Long,
        publish: (Replies) -> Unit = {}
    ): Replies {
        val inputs = requests.mapObjects { it.getString("input") }
        return gate.run(inputs) {
            val replies = Replies()
            for (i in inputs.indices) {
                if (!generation.valid(ticket)) throw CancellationException()
                replies.ensureRoom(inputs.size - i)
                try {
                    checked {
                        replies.add(translateOne(requests.getJSONObject(i), generation, ticket).strictText())
                    }
                } catch (e: TranslationError) {
                    // A cancelled call must not impose a network cooldown on the next capture.
                    if (!generation.valid(ticket) && !e.kind.authoritative) throw CancellationException()
                    throw e
                }
            }
            if (!generation.valid(ticket)) throw CancellationException()
            // Native speaker stripping can reject a syntactically valid but unusable completion.
            // Only reset the gate after the core accepts the entire batch.
            try {
                publish(replies)
            } catch (e: StaleTicket) {
                throw e
            } catch (e: InvalidCoreInput) {
                throw e
            } catch (_: IllegalArgumentException) {
                if (!generation.valid(ticket)) throw CancellationException()
                fail(Failure.Protocol)
            }
            replies
        }
    }

    internal fun translate(task: JSONObject): String =
        translateBatch(JSONArray().put(task), CaptureGeneration(), 0).array().single().strictText()

    fun probe() = probe(CaptureGeneration())

    internal fun probe(generation: CaptureGeneration) = gate.run(null) {
        checked {
            if (local != null) {
                local.benchmark(generation)
                return@checked Unit
            }
            val deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(probeMs)
            fun send(fallback: Boolean) = request(MobileCore.probe(config, ep, fallback), generation, 0, deadline)
            val first = send(false)
            val body = first ?: requireNotNull(send(true))
            MobileCore.parse(provider, ep, body, probe = true, fallback = first == null)
            Unit
        }
    }
}
