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
    DEEPL("deepl", "DeepL API", "https://api-free.deepl.com")
}
const val DEEPL_PRO = "https://api.deepl.com"
data class Configuration(val provider: Provider, val url: String = provider.defaultUrl,
                         val model: String = provider.defaultModel, val region: String = "")
data class Endpoint(val origin: String, val chat: String, val probe: String, val needsKey: Boolean,
                    val models: String = "")

enum class Failure(val description: String) {
    Auth("인증 키 또는 리전을 확인하세요"), Quota("할당량 소진 · 번역 중지"),
    RateLimit("요청 한도 초과"), Input("입력 형식 또는 길이 오류"),
    Endpoint("서버 주소 또는 모델 경로 확인"), Protocol("서버 응답 형식 오류"), Network("서버 연결 실패"),
    BatchLimit("일부 항목은 다음 스캔에서 번역합니다")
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
    private val parallelism: Int = 3
) : Closeable {
    private val http = Executors.newFixedThreadPool(parallelism.also { require(it in 2..4) }) {
        Thread(it, "ui-translation")
    }

    // Called from the tail of the serial OCR queue, after the last batch joins.
    override fun close() {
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

    init { if (ep.needsKey && key.isBlank()) fail(Failure.Auth) }


    private fun payload(task: JSONObject): ByteArray {
        val input = task.getString("input")
        require(input.isNotBlank())
        input.utf8()
        val body = when (provider) {
            Provider.AZURE -> {
                if (input.length > 50000) fail(Failure.Input)
                JSONArray().put(JSONObject().put("Text", input))
            }
            Provider.GOOGLE -> JSONObject().put("q", JSONArray().put(input))
                .put("source", "ja").put("target", "ko").put("format", "text")
            Provider.DEEPL -> JSONObject().put("text", JSONArray().put(input))
                .put("source_lang", "JA").put("target_lang", "KO").apply {
                    val history = history(task)
                    if (history.isNotEmpty()) put("context", history.joinToString("\n") { it.getString("source") })
                }
            else -> chat(task, input)
        }.toString().utf8()
        if (provider == Provider.GOOGLE && body.size > 100_000) fail(Failure.Input)
        return body
    }

    private fun history(task: JSONObject) = if (task.optBoolean("dialogue"))
        task.optJSONArray("context")?.mapObjects { it }?.takeLast(4).orEmpty() else emptyList()

    private fun chat(task: JSONObject, input: String, probe: Boolean = false): JSONObject {
        val terms = task.optJSONArray("terms") ?: JSONArray()
        val messages = JSONArray()
        fun add(role: String, value: String) {
            messages.put(JSONObject().put("role", role).put("content", value))
        }
        val pfn = provider == Provider.PFN_PLAMO
        val body = JSONObject().put("model", config.model).put("temperature", 0)
        if (!pfn) body.put("stream", false)
        if (pfn || provider == Provider.PLAMO) {
            val kwargs = JSONObject().put("source_lang", "ja").put("target_lang", "ko")
            if (terms.length() > 0) kwargs.put("glossary", terms)
            body.put("chat_template_kwargs", kwargs)
            if (!pfn) body.put("cache_prompt", true)
                .put("stop", JSONArray().put("<|plamo:tag|>").put("<|plamo:bos|>"))
        } else {
            val glossary = terms.mapObjects { it.getString("source") + " => " + it.getString("target") }
            add("system", "Translate Japanese game dialogue and labels to natural Korean. " +
                "Return only the translation. Preserve line breaks and speaker tone.\n" + glossary.joinToString("\n"))
        }
        history(task).forEach { add("user", it.getString("source")); add("assistant", it.getString("target")) }
        add("user", input)
        // PFN sizes normal translations from the input token count.
        if (probe) body.put("max_tokens", 16)
        else if (!pfn) body.put("max_tokens", (input.length * 3 + 32).coerceIn(64, 4096))
        return body.put("messages", messages)
    }

    private fun request(
        path: String, payload: ByteArray?, generation: CaptureGeneration, ticket: Long,
        deadline: Long? = null, allowMissing: Boolean = false
    ): String? {
        val builder = Request.Builder().url(ep.origin + path)
        when (provider) {
            Provider.GOOGLE -> builder.header("X-Goog-Api-Key", key)
            Provider.AZURE -> {
                builder.header("Ocp-Apim-Subscription-Key", key)
                if (config.region.isNotEmpty()) builder.header("Ocp-Apim-Subscription-Region", config.region)
            }
            Provider.DEEPL -> builder.header("Authorization", "DeepL-Auth-Key $key")
            else -> if (key.isNotEmpty()) builder.header("Authorization", "Bearer $key")
        }
        if (payload != null) {
            val type = if (provider == Provider.PFN_PLAMO) "application/json" else "application/json; charset=utf-8"
            builder.post(payload.toRequestBody(type.toMediaType()))
        }
        if (provider == Provider.PLAMO) builder.header("Connection", "close")
        return execute(builder, generation, ticket, deadline) { response ->
            if (allowMissing && response.code == 404) return@execute null
            if (response.code in 300..399) fail(Failure.Protocol)
            if (!response.isSuccessful) {
                // Only these cloud responses can refine the status with provider-specific codes.
                val refine = when (provider) {
                    Provider.GOOGLE, Provider.AZURE -> response.code == 400 || response.code == 403
                    Provider.PFN_PLAMO -> response.code == 400
                    else -> false
                }
                if (!refine) fail(classify(provider, response.code, ""))
                val detail = try {
                    val body = response.body
                    val cap = 16L * 1024
                    if (body == null || body.contentLength() > cap || body.source().request(cap + 1)) ""
                    else body.source().readByteArray().strictText()
                } catch (_: IOException) {
                    "" // A reset or invalid UTF-8 cannot turn a known HTTP error into a network retry.
                } catch (_: IllegalArgumentException) {
                    ""
                }
                fail(classify(provider, response.code, detail))
            }
            val body = response.body ?: fail(Failure.Protocol)
            val cap = 512L * 1024
            if (body.contentLength() > cap || body.source().request(cap + 1)) fail(Failure.Protocol)
            body.source().readByteArray().strictText()
        }
    }

    private fun execute(builder: Request.Builder, generation: CaptureGeneration, ticket: Long,
                        deadline: Long?, read: (Response) -> String?): String? {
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

    private fun JSONArray.singleObject(): JSONObject {
        require(length() == 1)
        return getJSONObject(0)
    }

    private fun parse(text: String): String {
        val obj = if (provider == Provider.AZURE) JSONArray(text).singleObject() else JSONObject(text)
        val value = when (provider) {
            Provider.PLAMO, Provider.PFN_PLAMO, Provider.OPENAI -> {
                val choice = obj.getJSONArray("choices").getJSONObject(0)
                if (provider == Provider.PFN_PLAMO) require(choice.opt("finish_reason") == "stop")
                else require(choice.optString("finish_reason") in listOf("", "stop"))
                choice.getJSONObject("message").get("content")
            }
            Provider.GOOGLE -> obj.getJSONObject("data").getJSONArray("translations").singleObject().get("translatedText")
            else -> obj.getJSONArray("translations").singleObject().get("text")
        }
        require(value is String && value.isNotBlank())
        value.utf8()
        return value.trim()
    }

    internal fun translateUi(
        requests: JSONArray, identity: List<String>, generation: CaptureGeneration, ticket: Long,
        publish: (List<IndexedReply>, UiStatus) -> Unit
    ): TranslationError? {
        val tasks = requests.mapObjects { it }
        val inputs = tasks.mapIndexed { i, task ->
            require(task.get("index") == i)
            task.getString("input")
        }
        val batch = UiReplies(inputs)
        fun worker() {
            while (generation.valid(ticket)) {
                val index = batch.claim() ?: return
                try {
                    val bytes = checked {
                        val response = request(ep.chat, payload(tasks[index]), generation, ticket)
                        parse(requireNotNull(response)).utf8()
                    }
                    batch.finish(index, bytes)
                } catch (e: TranslationError) {
                    batch.finish(index, null, e.kind)
                } catch (_: CancellationException) {
                    return
                }
            }
        }
        try {
            gate.run(identity, inputs) {
                val workers = List(minOf(parallelism, inputs.size)) { http.submit(::worker) }
                var thrown: Throwable? = null
                for (future in workers) {
                    try { future.get() } catch (e: ExecutionException) { thrown = e.cause ?: e }
                }
                val failure = batch.failure
                // A provider suspension applies to the configuration even when
                // the frame became stale while the other workers drained.
                if (failure?.kind?.suspends == true) throw failure
                thrown?.let { throw it }
                if (!generation.valid(ticket)) throw CancellationException()
                if (failure != null) throw failure
                publish(batch.values, if (batch.budgetFull) UiStatus.PARTIAL else UiStatus.COMPLETE)
            }
            return if (batch.budgetFull) TranslationError(Failure.BatchLimit) else null
        } catch (e: TranslationError) {
            if (!generation.valid(ticket)) throw CancellationException()
            // FailureGate has already recorded the batch. A stale publication
            // cannot undo it. Suppressed batches have no fresh replies.
            publish(batch.values, UiStatus.PARTIAL)
            return e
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
                        val body = payload(requests.getJSONObject(i))
                        val response = request(ep.chat, body, generation, ticket)
                        replies.add(parse(requireNotNull(response)))
                    }
                } catch (e: TranslationError) {
                    // A cancelled call must not impose a network cooldown on the next capture.
                    if (!generation.valid(ticket)) throw CancellationException()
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

    private fun validText(value: Any?) = value is String && value.isNotBlank() && value.utf8().isNotEmpty()
    private fun number(value: Any?): Double {
        require(value is Number)
        return value.toDouble().also { require(it.isFinite() && it >= 0) }
    }

    private fun entries(array: JSONArray, key: String) {
        require(array.length() > 0)
        for (i in 0 until array.length()) require(validText(array.getJSONObject(i).get(key)))
    }

    fun probe() = gate.run(null) { checkProbe() }

    private fun checkProbe() = checked {
        val deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(probeMs)
        val generation = CaptureGeneration()
        val body = when (provider) {
            Provider.AZURE -> payload(JSONObject().put("input", "あ"))
            Provider.PFN_PLAMO -> chat(JSONObject(), "こんにちは。", probe = true).toString().utf8()
            else -> null
        }
        val text = request(ep.probe, body, generation, 0, deadline, allowMissing = provider == Provider.PLAMO)
        if (provider == Provider.AZURE || provider == Provider.PFN_PLAMO) {
            require(parse(requireNotNull(text)).any { it in '가'..'힣' })
        } else {
            val response = text ?: run {
                require(ep.models.isNotBlank())
                requireNotNull(request(ep.models, null, generation, 0, deadline))
            }
            val obj = JSONObject(response)
            require(!obj.has("error"))
            when (provider) {
                Provider.OPENAI -> if (ep.probe == "/api/v1/key") {
                    val data = obj.getJSONObject("data")
                    require(validText(data.opt("label")) || number(data.opt("usage")) >= 0)
                } else entries(obj.getJSONArray("data"), "id")
                Provider.PLAMO -> if (text == null) entries(obj.getJSONArray("data"), "id") else {
                    require(!obj.has("data") && (obj.has("ok") || obj.has("status")))
                    if (obj.has("ok")) require(obj.get("ok") == true)
                    if (obj.has("status")) require(obj.get("status") == "ok")
                }
                Provider.GOOGLE -> entries(obj.getJSONObject("data").getJSONArray("languages"), "language")
                Provider.DEEPL -> for (field in listOf("character_count", "character_limit"))
                    require(number(obj.get(field)) % 1.0 == 0.0)
                else -> error("Provider")
            }
        }
    }
}
