package dev.miltkozi.madodra

import okhttp3.mockwebserver.MockResponse
import okhttp3.mockwebserver.MockWebServer
import okio.Buffer
import org.json.JSONArray
import org.json.JSONObject
import org.junit.After
import org.junit.Assert.*
import org.junit.Before
import org.junit.Test
import java.net.InetAddress
import java.util.concurrent.CancellationException
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import okhttp3.mockwebserver.SocketPolicy

class TranslatorTest {
    private val server = MockWebServer()
    private val chat = """{"choices":[{"message":{"content":"번역"},"finish_reason":"stop"}]}"""
    private val keyInfo = """{"data":{"label":"ok"}}"""
    private val azure = """[{"translations":[{"text":"번역"}]}]"""
    private val task = JSONObject().put("input", "魔法少女").put("dialogue", true)
        .put("terms", JSONArray().put(JSONObject().put("source", "魔法").put("target", "마법")))
        .put("context", JSONArray().apply {
            repeat(5) { put(JSONObject().put("source", "ja" + it).put("target", "ko" + it)) }
        })

    @Before fun start() { server.start(InetAddress.getByName("127.0.0.1"), 0) }
    @After fun stop() { server.shutdown() }

    // Only the transport is injected here. The device suite exercises the actual native URL policy.
    private fun client(p: Provider, region: String = "", pro: Boolean = false, probeMs: Long = 6000): Translator {
        val (path, probe) = when (p) {
            Provider.ON_DEVICE -> error("On-device translation has no HTTP transport")
            Provider.PLAMO -> "/v1/chat/completions" to "/health"
            Provider.PFN_PLAMO -> "/v1/chat/completions".let { it to it }
            Provider.OPENAI -> "/api/v1/chat/completions" to "/api/v1/key"
            Provider.GOOGLE -> "/language/translate/v2" to "/language/translate/v2/languages?target=ko"
            Provider.AZURE -> "/translate?api-version=3.0&from=ja&to=ko".let { it to it }
            Provider.DEEPL -> "/v2/translate" to "/v2/usage"
        }
        val config = Configuration(p, if (pro) DEEPL_PRO else p.defaultUrl, region = region)
        return Translator(config, Endpoint("http://127.0.0.1:" + server.port, path, probe, true, "/v1/models"), "fake", probeMs = probeMs)
    }

    private fun reply(body: String, code: Int = 200) {
        server.enqueue(MockResponse().setResponseCode(code).setBody(body))
    }

    private fun failure(kind: Failure, fn: () -> Unit) {
        assertEquals(kind, assertThrows(TranslationError::class.java, fn).kind)
    }

    private fun interruptedError(code: Int) {
        server.enqueue(MockResponse().setResponseCode(code)
            .setBody("x".repeat(8192)).setSocketPolicy(SocketPolicy.DISCONNECT_DURING_RESPONSE_BODY))
    }

    @Test fun localPlamoClosesEveryConnection() {
        val c = client(Provider.PLAMO)
        repeat(3) {
            server.enqueue(MockResponse().setBody(chat).setSocketPolicy(SocketPolicy.DISCONNECT_AT_END))
            assertEquals("번역", c.translate(task))
            val request = server.takeRequest()
            assertEquals("close", request.getHeader("Connection"))
            assertEquals(0, request.sequenceNumber)
        }
        assertEquals(3, server.requestCount)
    }

    @Test fun cloudSurvivesPeerClosingIdleConnection() {
        val c = client(Provider.OPENAI)
        server.enqueue(MockResponse().setBody(chat).setSocketPolicy(SocketPolicy.DISCONNECT_AT_END))
        reply(keyInfo)
        reply(chat)
        assertEquals("번역", c.translate(task))
        // Only a GET may recover if the FIN races with request transmission.
        c.probe()
        assertEquals("번역", c.translate(task))
        for ((method, sequence) in listOf("POST" to 0, "GET" to 0, "POST" to 1)) {
            val request = server.takeRequest()
            assertEquals(method, request.method)
            assertEquals("Keep-Alive", request.getHeader("Connection"))
            assertEquals(sequence, request.sequenceNumber)
        }
        assertEquals(3, server.requestCount)
    }

    @Test fun paidPostIsNeverReplayedAfterTransmissionStarts() {
        val c = client(Provider.OPENAI)
        reply(keyInfo)
        c.probe()
        server.enqueue(MockResponse().setSocketPolicy(SocketPolicy.DISCONNECT_AFTER_REQUEST))
        reply(chat)
        failure(Failure.Network) { c.translate(task) }
        assertEquals(2, server.requestCount)
        assertEquals("GET", server.takeRequest().method)
        val paid = server.takeRequest()
        assertEquals(1, paid.sequenceNumber)
        assertEquals("POST", paid.method)
        assertTrue(paid.bodySize > 0)
    }

    @Test fun pooledGetCanRecoverFromPreResponseDisconnect() {
        val c = client(Provider.OPENAI)
        reply(chat)
        c.translate(task)
        server.enqueue(MockResponse().setSocketPolicy(SocketPolicy.DISCONNECT_AFTER_REQUEST))
        reply(keyInfo)
        c.probe()
        assertEquals(3, server.requestCount)
        assertEquals(0, server.takeRequest().sequenceNumber)
        val lost = server.takeRequest()
        val recovered = server.takeRequest()
        assertEquals(1, lost.sequenceNumber)
        assertEquals(0, recovered.sequenceNumber)
        assertEquals("GET", lost.method)
        assertEquals("GET", recovered.method)
        assertEquals(lost.path, recovered.path)
    }

    @Test fun freshDisconnectAndRefusedConnectionFailWithoutRecovery() {
        server.enqueue(MockResponse().setSocketPolicy(SocketPolicy.DISCONNECT_AFTER_REQUEST))
        reply(chat)
        failure(Failure.Network) { client(Provider.OPENAI).translate(task) }
        assertEquals(1, server.requestCount)
        val down = client(Provider.OPENAI)
        server.shutdown()
        failure(Failure.Network) { down.translate(task) }
    }

    @Test fun pooledProbeTimeoutDoesNotReplay() {
        val c = client(Provider.OPENAI, probeMs = 500)
        reply(chat)
        c.translate(task)
        server.enqueue(MockResponse().setHeadersDelay(1, TimeUnit.SECONDS).setBody("{}"))
        reply(keyInfo)
        failure(Failure.Network) { c.probe() }
        assertEquals(2, server.requestCount)
        assertEquals(0, server.takeRequest().sequenceNumber)
        assertEquals(1, server.takeRequest().sequenceNumber)
    }

    @Test fun lostGetRetryDoesNotStartAThirdAttempt() {
        val c = client(Provider.OPENAI)
        reply(chat)
        c.translate(task)
        repeat(2) { server.enqueue(MockResponse().setSocketPolicy(SocketPolicy.DISCONNECT_AFTER_REQUEST)) }
        reply(keyInfo)
        failure(Failure.Network) { c.probe() }
        assertEquals(3, server.requestCount)
    }

    @Test fun pooledGetDoesNotRetryOnStatusOrBrokenBody() {
        for (code in listOf(401, 503, 200)) {
            val c = client(Provider.OPENAI)
            reply(chat)
            assertEquals("번역", c.translate(task))
            if (code != 200) server.enqueue(MockResponse().setResponseCode(code).setHeader("Retry-After", "0"))
            else interruptedError(code)
            reply(keyInfo)
            val before = server.requestCount
            failure(if (code == 401) Failure.Auth else Failure.Network) { c.probe() }
            assertEquals(before + 1, server.requestCount)
            client(Provider.OPENAI).probe()
        }
    }

    private fun pfnRequest(probe: Boolean = false): JSONObject {
        val request = server.takeRequest(2, TimeUnit.SECONDS)!!
        assertEquals("POST", request.method)
        assertEquals("/v1/chat/completions", request.path)
        assertEquals("Bearer fake", request.getHeader("Authorization"))
        assertEquals("application/json", request.getHeader("Content-Type"))
        val body = JSONObject(request.body.readUtf8())
        val fields = setOf("model", "temperature", "messages", "chat_template_kwargs")
        assertEquals(if (probe) fields + "max_tokens" else fields, body.keys().asSequence().toSet())
        assertEquals("plamo-3.0-translate-trial", body.getString("model"))
        assertEquals(0, body.getInt("temperature"))
        // Shared desktop/mobile PFN probe budget. Normal requests leave sizing to PFN.
        if (probe) assertEquals(32, body.getInt("max_tokens"))
        else assertFalse(body.has("max_tokens"))
        val kwargs = body.getJSONObject("chat_template_kwargs")
        assertEquals("ja", kwargs.getString("source_lang"))
        assertEquals("ko", kwargs.getString("target_lang"))
        return body
    }

    @Test fun pfnDialogueUsesOnlyPairedHistoryAndGlossary() {
        reply(chat)
        assertEquals("번역", client(Provider.PFN_PLAMO).translate(task))
        val body = pfnRequest()
        val expected = (1..4).flatMap { listOf("user" to "ja$it", "assistant" to "ko$it") } + ("user" to "魔法少女")
        assertEquals(expected, body.getJSONArray("messages").mapObjects { it.getString("role") to it.getString("content") })
        val terms = body.getJSONObject("chat_template_kwargs").getJSONArray("glossary")
        assertEquals(listOf("魔法" to "마법"), terms.mapObjects { it.getString("source") to it.getString("target") })
    }

    @Test fun pfnUiAndProbeOmitGlossaryAndHistory() {
        val c = client(Provider.PFN_PLAMO)
        reply(chat)
        c.translate(task.put("dialogue", false).put("terms", JSONArray()))
        reply(chat)
        c.probe()
        for ((probe, input) in listOf(false to "魔法少女", true to "こんにちは。")) {
            val body = pfnRequest(probe)
            assertEquals(setOf("source_lang", "target_lang"), body.getJSONObject("chat_template_kwargs").keys().asSequence().toSet())
            assertEquals(listOf("user" to input),
                body.getJSONArray("messages").mapObjects { it.getString("role") to it.getString("content") })
        }
        reply("""{"data":[{"id":"model"}]}""")
        failure(Failure.Protocol) { c.probe() }
    }

    @Test fun pfnRequiresExplicitStopForTranslationAndProbe() {
        for (reason in listOf(null, "", JSONObject.NULL, "length")) {
            val body = JSONObject(chat)
            body.getJSONArray("choices").getJSONObject(0).put("finish_reason", reason)
            reply(body.toString())
            failure(Failure.Protocol) { client(Provider.PFN_PLAMO).translate(task) }
            reply(body.toString())
            failure(Failure.Protocol) { client(Provider.PFN_PLAMO).probe() }
        }
        assertEquals(8, server.requestCount)
    }

    @Test fun pfnIncompatibleModelSuspendsAcrossDifferentInputs() {
        val c = client(Provider.PFN_PLAMO)
        reply("""{"error":{"message":"Model does not support chat_template_kwargs","param":"model"}}""", 400)
        reply(chat)
        failure(Failure.Endpoint) { c.translate(task) }
        val next = assertThrows(TranslationError::class.java) {
            c.translate(JSONObject().put("input", "別の台詞"))
        }
        assertEquals(Failure.Endpoint, next.kind)
        assertTrue(next.suppressedRequest)
        assertEquals(1, server.requestCount)
    }

    @Test fun pfnGenericBadRequestIsInputAndOnlyExplicitConfigurationErrorsSuspend() {
        val c = client(Provider.PFN_PLAMO)
        reply("""{"error":{"param":"messages[0].content"}}""", 400)
        failure(Failure.Input) { c.translate(task) }
        reply(chat)
        assertEquals("번역", c.translate(JSONObject().put("input", "別の台詞")))
        // Shared desktop/mobile policy. Unknown 400 blocks only this input.
        // Explicit model/template errors still suspend the entire configuration.
        assertEquals(Failure.Input, classify(Provider.PFN_PLAMO, 400, ""))
        assertEquals(Failure.Input, classify(Provider.PFN_PLAMO, 400, """{"detail":"invalid"}"""))
        assertEquals(Failure.Endpoint, classify(Provider.PFN_PLAMO, 400, """{"error":{"param":"chat_template_kwargs"}}"""))
    }

    @Test fun pfnEndpointRequiresKeyAndChatProbe() {
        val p = Provider.PFN_PLAMO
        assertEquals("pfn_plamo", p.key)
        assertEquals("https://api.platform.preferredai.jp/v1/chat/completions", p.defaultUrl)
        val path = "/v1/chat/completions"
        fun endpoint(probe: String, key: Int) =
            decodeEndpoint(p, "https://api.platform.preferredai.jp:443\n$path\n$probe\n$key\n/v1/models".utf8())
        assertThrows(IllegalArgumentException::class.java) { endpoint(path, 0) }
        assertThrows(IllegalArgumentException::class.java) { endpoint("/health", 1) }
        failure(Failure.Auth) { Translator(Configuration(p), endpoint(path, 1), "") }
        assertEquals(0, server.requestCount)
        reply("{}", 422)
        failure(Failure.Input) { client(p).translate(task) }
    }

    @Test fun pfnCredentialsAreAuthenticatedPerOriginAndProvider() {
        val cipher = SecretCipher(javax.crypto.KeyGenerator.getInstance("AES").apply { init(256) }.generateKey())
        val origin = "https://api.platform.preferredai.jp:443"
        val p = Provider.PFN_PLAMO
        val data = cipher.encrypt(p, origin, "synthetic-test")
        assertEquals("synthetic-test", cipher.decrypt(p, origin, data))
        assertFalse(data.contentEquals(cipher.encrypt(p, origin, "synthetic-test")))
        assertThrows(javax.crypto.AEADBadTagException::class.java) { cipher.decrypt(Provider.PLAMO, origin, data) }
        assertThrows(javax.crypto.AEADBadTagException::class.java) { cipher.decrypt(p, "https://example.com:443", data) }
    }

    @Test fun interruptedStatusOnlyErrorsStillSuspend() {
        for ((code, kind) in listOf(401 to Failure.Auth, 402 to Failure.Quota,
            404 to Failure.Endpoint, 456 to Failure.Quota)) {
            val c = client(if (code == 456) Provider.DEEPL else Provider.OPENAI)
            interruptedError(code)
            val before = server.requestCount
            failure(kind) { c.translate(task) }
            failure(kind) { c.translate(task) }
            assertEquals(before + 1, server.requestCount)
        }
    }

    @Test fun interruptedCloudErrorsFallBackToStatus() {
        for (provider in listOf(Provider.GOOGLE, Provider.AZURE)) {
            for (code in listOf(400, 403, 429)) {
                val expected = when {
                    code == 429 -> Failure.RateLimit
                    code == 400 && provider == Provider.AZURE -> Failure.Input
                    else -> Failure.Auth
                }
                interruptedError(code)
                val c = client(provider)
                failure(expected) { c.translate(task) }
            }
        }
    }

    @Test fun interruptedSuccessIsStillANetworkFailure() {
        interruptedError(200)
        failure(Failure.Network) { client(Provider.OPENAI).translate(task) }
    }

    @Test fun remoteTemplateAndContext() {
        val c = client(Provider.PLAMO)
        reply("""{"status":"ok"}""")
        c.probe()
        assertEquals("/health", server.takeRequest().path)
        reply(chat)
        assertEquals("번역", c.translate(task))
        val r = server.takeRequest()
        assertEquals("/v1/chat/completions", r.path)
        val obj = JSONObject(r.body.readUtf8())
        val messages = obj.getJSONArray("messages")
        assertEquals(9, messages.length())
        assertEquals("ja1", messages.getJSONObject(0).getString("content"))
        assertEquals("ko4", messages.getJSONObject(7).getString("content"))
        val args = obj.getJSONObject("chat_template_kwargs")
        assertEquals("ja", args.getString("source_lang"))
        assertEquals("ko", args.getString("target_lang"))
        assertEquals("마법", args.getJSONArray("glossary").getJSONObject(0).getString("target"))
    }

    @Test fun openRouterKeyAndChat() {
        val c = client(Provider.OPENAI)
        reply("""{"data":{"usage":0}}""")
        c.probe()
        val key = server.takeRequest()
        assertEquals("/api/v1/key", key.path)
        assertEquals("GET", key.method)
        assertEquals("Bearer fake", key.getHeader("Authorization"))
        reply(chat)
        assertEquals("번역", c.translate(task))
        val r = server.takeRequest()
        assertEquals("/api/v1/chat/completions", r.path)
        val obj = JSONObject(r.body.readUtf8())
        assertEquals("qwen/qwen3-30b-a3b-instruct-2507", obj.getString("model"))
        val messages = obj.getJSONArray("messages")
        assertEquals(10, messages.length())
        assertTrue(messages.getJSONObject(0).getString("content").contains("魔法 => 마법"))
    }

    @Test fun hostJniUsesPortablePromptAndUtf16Budgets() {
        val ep = Endpoint("https://example.com", "/v1/chat/completions", "/health", false)
        fun payload(provider: Provider, value: String, dialogue: Boolean): JSONObject {
            val config = Configuration(provider, model = if (provider == Provider.PLAMO) "" else "test")
            val spec = MobileCore.translation(config, ep, task.put("input", value).put("dialogue", dialogue))
            assertEquals("POST", spec.method)
            assertEquals(ep.chat, spec.path)
            return JSONObject(spec.body.strictText())
        }
        val story = payload(Provider.OPENAI, "1234567890𠮷", true)
        assertEquals(68, story.getInt("max_tokens"))
        val prompt = story.getJSONArray("messages").getJSONObject(0).getString("content")
        assertTrue(prompt.contains("Magia Exedra"))
        assertTrue(prompt.endsWith("without explanations, notes or quotation marks.\nGlossary:\n魔法 => 마법"))
        assertEquals(512, payload(Provider.OPENAI, "あ".repeat(2000), false).getInt("max_tokens"))
        val remote = payload(Provider.PLAMO, "123𠮷", false)
        assertEquals("plamo-3-translate", remote.getString("model"))
        assertEquals(27, remote.getInt("max_tokens"))
        assertFalse(payload(Provider.PLAMO, "台詞", true).has("max_tokens"))
    }

    @Test fun hostJniRejectsInvalidMessagesAndRefinesCompleteErrorsOnly() {
        val ep = Endpoint("https://example.com", "/chat", "/health", false)
        for (body in listOf(chat.replace("\"stop\"", "null"), chat + "x", chat.replace("\"번역\"", "1"))) {
            assertThrows(CoreProtocolError::class.java) { MobileCore.parse(Provider.OPENAI, ep, body.utf8()) }
        }
        val detail = """{"error":{"code":"insufficient_quota"}}""".padEnd(16384)
        assertEquals(Failure.Quota, classify(Provider.OPENAI, 429, detail))
        assertEquals(Failure.RateLimit, classify(Provider.OPENAI, 429, detail + " "))
        assertEquals(Failure.Quota, classify(Provider.DEEPL, 403, """{"message":"Quota exceeded"}"""))
        assertEquals(Failure.Input, classify(Provider.OPENAI, 400, "{}"))
    }

    @Test fun openRouterQuotaSuspends() {
        val c = client(Provider.OPENAI)
        reply("{}", 402)
        failure(Failure.Quota) { c.translate(task) }
        failure(Failure.Quota) { c.probe() }
        assertEquals(1, server.requestCount)
    }

    @Test fun openRouterProbeRejectsMissingMetadata() {
        reply("""{"data":{}}""")
        failure(Failure.Protocol) { client(Provider.OPENAI).probe() }
    }

    @Test fun azureOptionalRegion() {
        for (region in listOf("", "koreacentral")) {
            reply(azure)
            assertEquals("번역", client(Provider.AZURE, region).translate(task))
            val r = server.takeRequest()
            assertEquals("/translate?api-version=3.0&from=ja&to=ko", r.path)
            assertEquals(region.ifEmpty { null }, r.getHeader("Ocp-Apim-Subscription-Region"))
            assertEquals("fake", r.getHeader("Ocp-Apim-Subscription-Key"))
            assertEquals("魔法少女", JSONArray(r.body.readUtf8()).getJSONObject(0).getString("Text"))
        }
    }

    @Test fun azureCharacterLimit() {
        val c = client(Provider.AZURE)
        reply(azure)
        c.translate(task.put("input", "あ".repeat(50000)))
        failure(Failure.Input) { c.translate(task.put("input", "あ".repeat(50001))) }
        assertEquals(1, server.requestCount)
    }

    @Test fun azureErrors() {
        for ((code, kind) in listOf(403000 to Failure.Auth, 403001 to Failure.Quota, 400000 to Failure.Input, 429000 to Failure.RateLimit)) {
            reply("""{"error":{"code":$code}}""", code / 1000)
            failure(kind) { client(Provider.AZURE).translate(task) }
        }
    }

    @Test fun googleHeaderOnly() {
        reply("""{"data":{"translations":[{"translatedText":"번역"}]}}""")
        assertEquals("번역", client(Provider.GOOGLE).translate(task))
        val r = server.takeRequest()
        assertEquals("/language/translate/v2", r.path)
        assertEquals("fake", r.getHeader("X-Goog-Api-Key"))
        assertNull(r.getHeader("Authorization"))
        val raw = r.body.readUtf8()
        assertFalse(raw.contains("fake"))
        val obj = JSONObject(raw)
        assertEquals("text", obj.getString("format"))
        assertEquals("魔法少女", obj.getJSONArray("q").getString(0))
    }

    @Test fun googleByteLimitIncludesEnvelope() {
        failure(Failure.Input) { client(Provider.GOOGLE).translate(task.put("input", "あ".repeat(33333))) }
        assertEquals(0, server.requestCount)
    }

    @Test fun googleErrors() {
        for ((reason, kind) in listOf("rateLimitExceeded" to Failure.RateLimit, "dailyLimitExceeded" to Failure.Quota,
            "forbidden" to Failure.Auth)) {
            reply("""{"error":{"errors":[{"reason":"$reason"}]}}""", 403)
            failure(kind) { client(Provider.GOOGLE).translate(task) }
        }
        reply("""{"error":{"details":[{"reason":"API_KEY_INVALID"}]}}""", 400)
        failure(Failure.Auth) { client(Provider.GOOGLE).translate(task) }
    }

    @Test fun deepLFreeAndPro() {
        assertEquals("https://api-free.deepl.com", Provider.DEEPL.defaultUrl)
        assertEquals("https://api.deepl.com", DEEPL_PRO)
        for (pro in listOf(false, true)) {
            val c = client(Provider.DEEPL, pro = pro)
            reply("""{"character_count":0,"character_limit":1000}""")
            c.probe()
            assertEquals("/v2/usage", server.takeRequest().path)
            reply("""{"translations":[{"text":"번역"}]}""")
            assertEquals("번역", c.translate(task))
            val r = server.takeRequest()
            assertEquals("/v2/translate", r.path)
            assertEquals("DeepL-Auth-Key fake", r.getHeader("Authorization"))
            val obj = JSONObject(r.body.readUtf8())
            assertEquals("KO", obj.getString("target_lang"))
            assertEquals("JA", obj.getString("source_lang"))
        }
    }

    @Test fun redirectsNeverFollowed() {
        server.enqueue(MockResponse().setResponseCode(307).addHeader("Location", server.url("/unexpected")))
        reply(chat)
        failure(Failure.Protocol) { client(Provider.PLAMO).translate(task) }
        assertEquals(1, server.requestCount)
    }

    @Test fun rejectsFixedAndChunkedOverflow() {
        val huge = " ".repeat(512 * 1024) + chat
        reply(huge)
        server.enqueue(MockResponse().setChunkedBody(huge, 8192))
        repeat(2) { failure(Failure.Protocol) { client(Provider.OPENAI).translate(task) } }
    }

    @Test fun rejectsMalformedUnicode() {
        server.enqueue(MockResponse().setBody(Buffer().write(byteArrayOf(0xc3.toByte(), 0x28))))
        failure(Failure.Protocol) { client(Provider.OPENAI).translate(task) }
        for (invalid in listOf("\\ud800", "\\udc00", "\\u0000")) {
            reply(chat.replace("번역", invalid))
            failure(Failure.Protocol) { client(Provider.OPENAI).translate(task) }
        }
        failure(Failure.Protocol) { client(Provider.OPENAI).translate(task.put("input", "\ud800")) }
        assertEquals(4, server.requestCount)
    }

    @Test fun rejectsUnicodeWhitespaceOnlyBeforePublishing() {
        for (blank in listOf("\u00a0", "\u2003", "\u3000\ufeff")) {
            reply(chat.replace("번역", blank))
            client(Provider.PLAMO).use { translator ->
                failure(Failure.Protocol) {
                    translator.translateBatch(JSONArray().put(task), CaptureGeneration(), 0) {
                        fail("Blank reply reached publication")
                    }
                }
            }
        }
        assertEquals(3, server.requestCount)
    }

    @Test fun rejectsTruncatedReply() {
        reply(chat.replace("stop", "length"))
        failure(Failure.Protocol) { client(Provider.OPENAI).translate(task) }
    }

    @Test fun cancellationRejectsLateCallsAndInterruptsRegisteredCalls() {
        val generation = CaptureGeneration()
        generation.select(7)
        val c = client(Provider.OPENAI)
        reply(chat)
        c.translate(task)
        assertEquals(0, server.takeRequest().sequenceNumber)
        val batch = JSONArray().put(task)
        val pool = Executors.newSingleThreadExecutor()
        server.enqueue(MockResponse().setSocketPolicy(SocketPolicy.NO_RESPONSE))
        try {
            val pending = pool.submit<Boolean> {
                try { c.translateBatch(batch, generation, 7); false }
                catch (_: CancellationException) { true }
            }
            assertEquals(1, server.takeRequest(3, TimeUnit.SECONDS)?.sequenceNumber)
            generation.invalidate()
            assertTrue(pending.get(3, TimeUnit.SECONDS))
            assertFalse(generation.select(9))
            val late = okhttp3.OkHttpClient().newCall(okhttp3.Request.Builder().url(server.url("/late")).build())
            assertThrows(CancellationException::class.java) { generation.execute(7, late) { fail() } }
            assertTrue(late.isCanceled())
            assertEquals(2, server.requestCount)
            reply(chat)
            assertEquals("번역", c.translate(task))
        } finally {
            generation.invalidate()
            pool.shutdownNow()
        }
    }

    @Test fun retiringOneBattleTicketInterruptsHttpAndReleasesTheOnlySlotWithoutClearingHud() {
        val id = CaptureGeneration()
        id.selectHud(2, true)
        val slot = java.util.concurrent.Semaphore(1)
        val pool = Executors.newSingleThreadExecutor()
        val c = client(Provider.OPENAI)
        server.enqueue(MockResponse().setSocketPolicy(SocketPolicy.NO_RESPONSE))
        val released = java.util.concurrent.CountDownLatch(1)
        try {
            assertTrue(slot.handoffTicket(id, 7, { Unit }, {}) {
                pool.execute {
                    try {
                        val request = task.put("index", 0).put("dialogue", false)
                        c.translateUi(JSONArray().put(request), listOf(request.getString("input")), id, 7) { _, _ ->
                            fail("A retired battle job cannot publish")
                        }
                    } catch (_: CancellationException) { released.countDown() }
                    finally { slot.release() }
                }
            })
            assertNotNull(server.takeRequest(3, TimeUnit.SECONDS))
            assertEquals(0, slot.availablePermits())
            id.retire(7)
            assertTrue(released.await(3, TimeUnit.SECONDS))
            assertTrue(slot.tryAcquire(3, TimeUnit.SECONDS))
            assertTrue(id.currentHud(2, true))
            assertTrue(id.select(8))
            id.retire(7)
            assertTrue(id.valid(8))
        } finally {
            id.invalidate()
            pool.shutdownNow()
            c.close()
        }
    }

    @Test fun oldTicketCannotStartCallOnSameGeneration() {
        val generation = CaptureGeneration()
        generation.select(5)
        val call = okhttp3.OkHttpClient().newCall(okhttp3.Request.Builder().url(server.url("/old")).build())
        generation.select(6)
        assertThrows(CancellationException::class.java) { generation.execute(5, call) { fail() } }
        assertEquals(0, server.requestCount)
    }

    @Test fun googleErrorPriorityMatchesDesktop() {
        for ((body, kind) in listOf(
            """{"message":"User Rate Limit Exceeded","status":"RESOURCE_EXHAUSTED"}""" to Failure.RateLimit,
            """{"message":"Rate Limit Exceeded"}""" to Failure.RateLimit,
            """{"message":"Daily Limit Exceeded"}""" to Failure.Quota,
            """{"message":"Billing Not Enabled"}""" to Failure.Quota,
            """{"status":"RESOURCE_EXHAUSTED"}""" to Failure.Quota,
            """{"message":"prefix User Rate Limit Exceeded"}""" to Failure.Auth,
            """{"errors":[{},{"reason":"forbidden"}],"message":"Rate Limit Exceeded"}""" to Failure.Auth,
            """{"details":[{"reason":"quotaExceeded"}],"message":"Rate Limit Exceeded"}""" to Failure.Quota,
            """{"errors":[{"reason":"RATE_LIMIT_EXCEEDED"}],"details":[{"reason":"QUOTA_EXCEEDED"}]}""" to Failure.RateLimit
        )) {
            reply("""{"error":$body}""", 403)
            failure(kind) { client(Provider.GOOGLE).translate(task) }
        }
        reply(" ".repeat(17000) + """{"error":{"message":"Rate Limit Exceeded"}}""", 403)
        failure(Failure.Auth) { client(Provider.GOOGLE).translate(task) }
    }

    @Test fun azureRejectsCoercions() {
        for (code in listOf("\"403001\"", "true", "null", "403001.5", "[]", "{}")) {
            reply("""{"error":{"code":$code}}""", 400)
            failure(Failure.Input) { client(Provider.AZURE).translate(task) }
        }
        reply("""{"error":{"code":403001}}""", 400)
        failure(Failure.Quota) { client(Provider.AZURE).translate(task) }
    }

    @Test fun oversizeReplyStopsBeforeNextPaidCall() {
        val c = client(Provider.PLAMO)
        val requests = JSONArray().put(task).put(task)
        reply(chat.replace("번역", "가".repeat(5462)))
        reply(chat)
        repeat(2) { failure(Failure.Input) { c.translateBatch(requests, CaptureGeneration(), 0) } }
        assertEquals(1, server.requestCount)
    }

    @Test fun batchBudgetStopsBeforeNextRequest() {
        val batch = JSONArray()
        repeat(34) {
            batch.put(task)
            reply(chat.replace("번역", "a".repeat(16384)))
        }
        failure(Failure.Input) { client(Provider.PLAMO).translateBatch(batch, CaptureGeneration(), 0) }
        assertEquals(32, server.requestCount)
    }

    @Test fun nativeRejectionCannotResetProtocolRetryCount() {
        var now = 0L
        val ep = Endpoint("http://127.0.0.1:" + server.port, "/chat", "/health", false)
        val c = Translator(Configuration(Provider.PLAMO), ep, "", FailureGate { now })
        repeat(3) {
            reply(chat)
            failure(Failure.Protocol) {
                c.translateBatch(JSONArray().put(task), CaptureGeneration(), 0) { throw IllegalArgumentException() }
            }
            now += 2000L
        }
        assertEquals(2, server.requestCount)
    }

    @Test fun invalidEndpointSuspendsAcrossBatches() {
        val c = client(Provider.OPENAI)
        reply("{}", 404)
        reply(chat)
        failure(Failure.Endpoint) { c.translate(task) }
        failure(Failure.Endpoint) { c.translate(task.put("input", "明日")) }
        assertEquals(1, server.requestCount)
    }

    @Test fun strictHealthAndFallback() {
        for (bad in listOf("""{"status":"ok","ok":false}""", """{"ok":"true"}""",
            """{"status":"bad","ok":true}""", """{"status":"ok","data":[]}""")) {
            reply(bad)
            failure(Failure.Protocol) { client(Provider.PLAMO).probe() }
            server.takeRequest()
        }
        reply("", 404)
        reply("""{"data":[{"id":"plamo-3-translate"}]}""")
        client(Provider.PLAMO).probe()
        assertEquals("/health", server.takeRequest().path)
        assertEquals("/v1/models", server.takeRequest().path)
        for (bad in listOf("""{"data":[]}""", """{"data":[{"id":"ok"},{"id":2}]}""",
            """{"data":[{"id":" "}]}""", """{"data":["model"]}""")) {
            reply("", 404)
            reply(bad)
            failure(Failure.Protocol) { client(Provider.PLAMO).probe() }
            reply(bad)
            val ep = Endpoint("http://127.0.0.1:" + server.port, "/chat", "/v1/models", false)
            failure(Failure.Protocol) { Translator(Configuration(Provider.OPENAI), ep, "").probe() }
        }
    }

    @Test fun probeFallbackSharesTheDeadline() {
        server.enqueue(MockResponse().setResponseCode(404).setHeadersDelay(300, TimeUnit.MILLISECONDS))
        server.enqueue(MockResponse().setBody("""{"data":[{"id":"ok"}]}""").setHeadersDelay(350, TimeUnit.MILLISECONDS))
        failure(Failure.Network) { client(Provider.PLAMO, probeMs = 500).probe() }
        assertEquals(2, server.requestCount)
    }

    @Test fun rejectsMalformedGoogleLanguagesAndDeepLUsage() {
        for (bad in listOf("[]", """[{"language":"ja"},{"language":2}]""", """[{"language":""}]""", """["ja"]""")) {
            reply("""{"data":{"languages":$bad}}""")
            failure(Failure.Protocol) { client(Provider.GOOGLE).probe() }
        }
        for (bad in listOf("true", "null", "1.1", "-1", "\"10\"")) {
            reply("""{"character_count":$bad,"character_limit":40}""")
            failure(Failure.Protocol) { client(Provider.DEEPL).probe() }
        }
        reply("""{"data":{"usage":"1","label":2}}""")
        failure(Failure.Protocol) { client(Provider.OPENAI).probe() }
    }
}
