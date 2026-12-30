package dev.miltkozi.madodra

import okhttp3.mockwebserver.Dispatcher
import okhttp3.mockwebserver.MockResponse
import okhttp3.mockwebserver.MockWebServer
import okhttp3.mockwebserver.RecordedRequest
import okhttp3.mockwebserver.SocketPolicy
import org.json.JSONArray
import org.json.JSONObject
import org.junit.After
import org.junit.Assert.*
import org.junit.Before
import org.junit.Test
import java.net.InetAddress
import java.util.concurrent.CancellationException
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger

class ParallelTranslationTest {
    private val server = MockWebServer()
    private val generation = CaptureGeneration().apply { select(17) }
    private val identity = List(10) { "label$it" }
    private var now = 0L
    private lateinit var translator: Translator

    @Before fun start() {
        server.start(InetAddress.getByName("127.0.0.1"), 0)
        translator = Translator(Configuration(Provider.PLAMO),
            Endpoint("http://127.0.0.1:" + server.port, "/chat", "", false), "", FailureGate { now })
    }

    @After fun close() {
        generation.invalidate()
        translator.close()
        server.shutdown()
    }

    private fun tasks(labels: List<String> = identity) = JSONArray().apply {
        labels.forEachIndexed { i, text ->
            put(JSONObject().put("index", i).put("input", text).put("dialogue", false))
        }
    }

    private fun success(value: String) = MockResponse().setBody(
        """{"choices":[{"message":{"content":"$value"},"finish_reason":"stop"}]}""")

    @Test fun boundedPoolKeepsNineSuccessesAndGatesShrinkingRetry() {
        val first = CountDownLatch(3)
        val active = AtomicInteger()
        val peak = AtomicInteger()
        server.dispatcher = object : Dispatcher() {
            override fun dispatch(request: RecordedRequest): MockResponse {
                val count = active.incrementAndGet()
                peak.updateAndGet { maxOf(it, count) }
                first.countDown()
                val ready = first.await(3, TimeUnit.SECONDS)
                val text = JSONObject(request.body.readUtf8()).getJSONArray("messages").getJSONObject(0)
                    .getString("content")
                active.decrementAndGet()
                return if (!ready || text == "label9") MockResponse().setBody("{}") else success("ok-$text")
            }
        }
        var published = 0
        val error = translator.translateUi(tasks(), identity, generation, 17) { replies, status ->
            published++
            assertEquals(UiStatus.PARTIAL, status)
            assertEquals((0..8).toSet(), replies.map { it.index }.toSet())
            replies.forEach { assertEquals("ok-label" + it.index, it.bytes.strictText()) }
        }
        assertEquals(1, published)
        assertEquals(Failure.Protocol, error?.kind)
        assertEquals(3, peak.get())
        fun retry() = translator.translateUi(tasks(listOf("label9")), identity, generation, 17) { rows, status ->
            assertTrue(rows.isEmpty())
            assertEquals(UiStatus.PARTIAL, status)
        }
        assertTrue(retry()!!.suppressedRequest)
        now = 2000
        assertFalse(retry()!!.suppressedRequest)
        now = 20000
        assertTrue(retry()!!.suppressedRequest)
        assertEquals(11, server.requestCount)
    }

    @Test fun firstFailureStopsClaimsAndSuspensionOutranksTransientAndLateSuccess() {
        val started = CountDownLatch(3)
        val index = AtomicInteger()
        server.dispatcher = object : Dispatcher() {
            override fun dispatch(request: RecordedRequest): MockResponse {
                val i = index.getAndIncrement()
                started.countDown()
                started.await(3, TimeUnit.SECONDS)
                return when (i) {
                    0 -> MockResponse().setResponseCode(500)
                    1 -> MockResponse().setResponseCode(401).setHeadersDelay(50, TimeUnit.MILLISECONDS)
                    else -> success("late").setBodyDelay(300, TimeUnit.MILLISECONDS)
                }
            }
        }
        val error = translator.translateUi(tasks(), identity, generation, 17) { replies, status ->
            assertEquals("late", replies.single().bytes.strictText())
            assertEquals(UiStatus.PARTIAL, status)
        }
        assertEquals(Failure.Auth, error?.kind)
        now = 60000
        val blocked = translator.translateUi(tasks(), listOf("different"), generation, 17) { rows, _ ->
            assertTrue(rows.isEmpty())
        }
        assertTrue(blocked!!.suppressedRequest)
        assertEquals(Failure.Auth, blocked.kind)
        assertEquals(3, server.requestCount)
    }

    @Test fun supersessionCancelsEveryBlockedHttpCallWithoutCooldown() {
        val executor = Executors.newSingleThreadExecutor()
        try {
            repeat(3) { server.enqueue(MockResponse().setSocketPolicy(SocketPolicy.NO_RESPONSE)) }
            val result = executor.submit<Boolean> {
                try {
                    translator.translateUi(tasks(), identity, generation, 17) { _, _ -> fail("stale publish") }
                    false
                } catch (_: CancellationException) { true }
            }
            repeat(3) { assertNotNull(server.takeRequest(4, TimeUnit.SECONDS)) }
            generation.select(18)
            assertTrue(result.get(3, TimeUnit.SECONDS))
            server.enqueue(success("fresh"))
            assertNull(translator.translateUi(tasks(identity.take(1)), identity, generation, 18) { rows, status ->
                assertEquals(UiStatus.COMPLETE, status)
                assertEquals("fresh", rows.single().bytes.strictText())
            })
            assertEquals(4, server.requestCount)
        } finally { executor.shutdownNow() }
    }

    @Test fun inFlightReservationsPreventOverbookingAndRefundUnusedBytes() {
        val batch = UiReplies(List(34) { "input$it" })
        repeat(30) { batch.finish(batch.claim()!!, ByteArray(REPLY_LIMIT)) }
        val first = batch.claim()!!
        val second = batch.claim()!!
        assertNull(batch.claim())
        batch.finish(first, ByteArray(1))
        assertNull(batch.claim())
        batch.finish(second, ByteArray(1))
        assertEquals(32, batch.claim())
        batch.finish(32, ByteArray(REPLY_LIMIT))
        assertNull(batch.claim())
        assertTrue(batch.budgetFull)
        assertNull(batch.failure)
        assertTrue(batch.values.sumOf { it.bytes.size } <= BATCH_LIMIT)
    }

    @Test fun aggregateLimitLeavesTheUnattemptedLabelEligibleOnTheNextScan() {
        val labels = List(33) { "item$it" }
        repeat(32) { server.enqueue(success("a".repeat(REPLY_LIMIT))) }
        server.enqueue(success("remaining"))
        val result = translator.translateUi(tasks(labels), labels, generation, 17) { rows, status ->
            assertEquals(UiStatus.PARTIAL, status)
            assertEquals((0..31).toSet(), rows.map { it.index }.toSet())
        }
        assertEquals(Failure.BatchLimit, result?.kind)
        assertEquals(32, server.requestCount)
        assertNull(translator.translateUi(tasks(labels.takeLast(1)), labels, generation, 17) { rows, status ->
            assertEquals(UiStatus.COMPLETE, status)
            assertEquals("remaining", rows.single().bytes.strictText())
        })
        assertEquals(33, server.requestCount)
    }

    @Test fun stalePublicationCannotLoseAnAuthoritativeProviderSuspension() {
        for ((code, kind) in listOf(401 to Failure.Auth, 402 to Failure.Quota, 404 to Failure.Endpoint)) {
            val ep = Endpoint("http://127.0.0.1:" + server.port, "/chat", "", false)
            Translator(Configuration(Provider.PLAMO), ep, "").use { client ->
                val before = server.requestCount
                server.enqueue(MockResponse().setResponseCode(code))
                assertThrows(StaleTicket::class.java) {
                    client.translateUi(tasks(identity.take(1)), identity, generation, 17) { _, _ ->
                        throw StaleTicket("screen changed")
                    }
                }
                val blocked = client.translateUi(tasks(), listOf("other"), generation, 17) { rows, _ ->
                    assertTrue(rows.isEmpty())
                }
                assertTrue(blocked!!.suppressedRequest)
                assertEquals(kind, blocked.kind)
                assertEquals(before + 1, server.requestCount)
            }
        }
    }

    @Test fun differentFailedLabelHasItsOwnProtocolRetry() {
        val gate = FailureGate { now }
        fun failed(item: String) = assertThrows(TranslationError::class.java) {
            gate.run(identity, listOf(item)) { throw TranslationError(Failure.Protocol, failedItem = item) }
        }
        assertFalse(failed("label2").suppressedRequest)
        assertFalse(failed("label3").suppressedRequest)
        assertTrue(failed("label3").suppressedRequest)
    }
}
