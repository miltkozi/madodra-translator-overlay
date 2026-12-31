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

    @Test fun battleBackoffDistinguishesProviderFailuresFromSuppressedPolls() {
        val title = listOf("未知の魔法")
        for (status in listOf(503, 429)) {
            server.enqueue(MockResponse().setResponseCode(status))
            server.enqueue(success("미지의 마법"))
            val attempts = server.requestCount
            val start = now
            fun poll() = translator.translateUi(tasks(title), title, generation, 17,
                retry = { delay, sent ->
                    assertEquals(2000L - (now - start), delay)
                    assertEquals(now == start, sent)
                }) { _, result ->
                assertEquals(if (now - start < 2000L) UiStatus.PARTIAL else UiStatus.COMPLETE, result)
            }
            assertFalse(poll()!!.suppressedRequest)
            repeat(6) {
                now += 320
                assertTrue(poll()!!.suppressedRequest)
            }
            assertEquals(attempts + 1, server.requestCount)
            now = start + 2000
            assertNull(poll())
            assertEquals(attempts + 2, server.requestCount)
        }
    }

    @Test fun stationary503ReusesObservedRowsAtTheProviderDeadline() {
        val plane = Plane(960, 540, 3840, 4)
        repeat(plane.w * plane.h) { plane.bytes.putInt(it * 4, 0x404040ff) }
        server.enqueue(MockResponse().setResponseCode(503))
        server.enqueue(success("복구"))
        MobileCore().use { core ->
            core.configure(CoreMode.AUTO)
            fun poll() = FrameReader.read(core, plane, true)
            assertTrue(poll().clear)
            Thread.sleep(430)
            val first = poll()
            val lines = listOf(Line("魔法少女", 400, 220, 120, 24))
            fun submit(d: Decision) {
                assertTrue(generation.select(d.ticket))
                val request = core.stageOcr(d.ticket, if (d.reuseUi) emptyList() else lines)
                var delay: Long? = null
                translator.translateUi(request.getJSONArray("requests"), listOf("魔法少女"), generation, d.ticket,
                    retry = { ms, _ -> delay = ms }) { answers, status ->
                    val batch = core.completeUi(d.ticket, answers, status, delay)
                    if (d.reuseUi) {
                        assertEquals("복구", batch.getJSONArray("captions").getJSONObject(0)
                            .getJSONObject("text").getString("target"))
                        assertEquals(-1L, batch.getLong("nextDueMs"))
                    } else {
                        assertFalse(batch.getBoolean("replace"))
                        assertEquals(2000L, batch.getLong("nextDueMs"))
                    }
                    core.commit(d.ticket)
                }
            }
            submit(first)
            val parked = poll()
            assertEquals(0L, parked.ticket)
            assertTrue(parked.nextDueMs in 1..2000L)
            Thread.sleep(parked.nextDueMs + 25)
            now += 2050
            val next = poll()
            assertTrue(next.reuseUi && next.ticket > first.ticket)
            submit(next)
            assertEquals(2, server.requestCount)
            assertEquals(-1L, poll().nextDueMs)
        }
    }

    @Test fun partialRateLimitRetainsItsRemainingCooldownAndPermanentInputStaysParked() {
        val labels = identity.take(2)
        server.enqueue(success("번역"))
        server.enqueue(MockResponse().setResponseCode(429))
        var remaining = -1L
        var delay = -1L
        val result = translator.translateUi(tasks(labels), identity, generation, 17, retry = { ms, _ -> delay = ms }) { replies, _ ->
            remaining = (1 - replies.single().index).toLong()
        }
        assertEquals(Failure.RateLimit, result?.kind)
        assertEquals(2000L, delay)
        val missing = tasks(listOf(labels[remaining.toInt()]))
        now = 900
        assertTrue(translator.translateUi(missing, identity, generation, 17, retry = { ms, _ -> delay = ms }) { _, _ -> }!!.suppressedRequest)
        assertEquals(1100L, delay)
        assertEquals(2, server.requestCount)
        now = 2000
        server.enqueue(MockResponse().setResponseCode(400))
        assertEquals(Failure.Input, translator.translateUi(missing, identity, generation, 17,
            retry = { ms, _ -> delay = ms }) { _, _ -> }?.kind)
        assertEquals(0L, delay)
        now = 40000
        assertTrue(translator.translateUi(missing, identity, generation, 17, retry = { ms, _ -> delay = ms }) { _, _ -> }!!.suppressedRequest)
        assertEquals(0L, delay)
        assertEquals(3, server.requestCount)
    }

    @Test fun framePipelinePreparesPatchesBeforeNativeCommitAndPublication() {
        val frame = Plane(960, 540, 3840, 4)
        repeat(frame.w * frame.h) { frame.bytes.putInt(it * 4, 0x404040ff) }
        val state = CaptureState().apply { choose(Mode.SCAN_PENDING) }
        val mockOcr = listOf(Line("魔法少女", 400, 220, 120, 24))
        server.enqueue(success("마법소녀"))
        MobileCore().use { core ->
            core.configure(CoreMode.UI)
            val initial = FrameReader.read(core, frame, true)
            assertTrue(initial.clear)
            assertEquals("capture", initial.clearReason)
            Thread.sleep(150)
            val ticket = FrameReader.read(core, frame, true).ticket
            assertTrue(ticket > 0 && generation.select(ticket))
            val staged = core.stageOcr(ticket, mockOcr)
            var draws = 0
            translator.translateUi(staged.getJSONArray("requests"), mockOcr.map { it.text }, generation, ticket) { answers, status ->
                val batch = core.completeUi(ticket, answers, status)
                fun prepare(failPatch: Boolean) = FrameJobRunner.prepare(batch, { rows ->
                    readCaptions(rows, frame.w, frame.h, true, false, null, { _, _ -> 0 }) { _, _ ->
                        if (failPatch) error("patch")
                        null
                    }
                }) {
                    check(generation.commit(ticket, { !FrameReader.read(core, frame, false).clear }) { core.commit(ticket) })
                }
                assertThrows(IllegalStateException::class.java) { prepare(true) }
                val rendered = prepare(false)
                assertEquals("마법소녀", rendered.single().text)
                fun publish() = FramePublisher.present(generation, ticket, state, true, rendered, { draws++ }, { fail() })
                publish()
                generation.select(0)
                publish()
                assertThrows(StaleTicket::class.java) { core.commit(ticket) }
            }
            assertEquals(1, draws)
            assertEquals(Mode.SCAN_FROZEN, state.active)
            assertEquals(1, server.requestCount)
        }
    }

    @Test fun badFirstLabelDoesNotBlockUnattemptedLabels() {
        server.dispatcher = object : Dispatcher() {
            override fun dispatch(request: RecordedRequest): MockResponse {
                val text = JSONObject(request.body.readUtf8()).getJSONArray("messages").getJSONObject(0)
                    .getString("content")
                return when (text) {
                    "label0" -> MockResponse().setResponseCode(400)
                    "label1" -> MockResponse().setBody("{}")
                    else -> success("ok-$text")
                }
            }
        }
        translator.translateUi(tasks(), identity, generation, 17) { replies, status ->
            assertEquals(UiStatus.PARTIAL, status)
            assertEquals((2..9).toSet(), replies.map { it.index }.toSet())
        }
        assertEquals(10, server.requestCount)
        for (time in listOf(2000L, 20000L)) {
            now = time
            translator.translateUi(tasks(listOf("label0", "label1", "new")), identity, generation, 17) { rows, status ->
                assertEquals(UiStatus.PARTIAL, status)
                assertEquals(2, rows.single().index)
            }
        }
        assertEquals(13, server.requestCount)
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
        val error = assertThrows(TranslationError::class.java) {
            translator.translateUi(tasks(), identity, generation, 17) { _, _ -> fail("terminal publication") }
        }
        assertEquals(Failure.Auth, error.kind)
        now = 60000
        val blocked = assertThrows(TranslationError::class.java) {
            translator.translateUi(tasks(), listOf("different"), generation, 17) { _, _ -> fail("blocked") }
        }
        assertTrue(blocked.suppressedRequest)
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
        for ((code, kind) in listOf(401 to Failure.Auth, 402 to Failure.Quota, 404 to Failure.Endpoint, 429 to Failure.RateLimit)) {
            val ep = Endpoint("http://127.0.0.1:" + server.port, "/chat", "", false)
            val stops = mutableListOf<Failure>()
            generation.select(17)
            Translator(Configuration(Provider.PLAMO), ep, "", suspendSession = {
                stops.add(it)
                generation.select(18)
            }).use { client ->
                val before = server.requestCount
                server.enqueue(MockResponse().setResponseCode(code))
                fun attempt() = client.translateUi(tasks(identity.take(1)), identity, generation, 17) { _, _ ->
                    if (kind.suspends) fail("terminal failure reached publication")
                    throw StaleTicket("screen changed")
                }
                if (kind.suspends) {
                    assertEquals(kind, assertThrows(TranslationError::class.java) { attempt() }.kind)
                    assertEquals(listOf(kind), stops)
                    assertFalse(generation.valid(17))
                    generation.select(17)
                    val blocked = assertThrows(TranslationError::class.java) { attempt() }
                    assertTrue(blocked.suppressedRequest)
                    assertEquals(kind, blocked.kind)
                    assertEquals(1, stops.size)
                } else {
                    assertThrows(StaleTicket::class.java) { attempt() }
                    assertTrue(stops.isEmpty())
                    val blocked = client.translateUi(tasks(), listOf("other"), generation, 17) { rows, _ ->
                        assertTrue(rows.isEmpty())
                    }
                    assertTrue(blocked!!.suppressedRequest)
                    assertEquals(kind, blocked.kind)
                }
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

    @Test fun unauthorizedResponseStopsTheSessionBeforeBlockedSiblingsDrain() {
        val started = CountDownLatch(3)
        val index = AtomicInteger()
        server.dispatcher = object : Dispatcher() {
            override fun dispatch(request: RecordedRequest): MockResponse {
                val i = index.getAndIncrement()
                started.countDown()
                started.await(3, TimeUnit.SECONDS)
                return if (i == 0) MockResponse().setResponseCode(401)
                    else MockResponse().setSocketPolicy(SocketPolicy.NO_RESPONSE)
            }
        }
        val stopped = CountDownLatch(1)
        val ep = Endpoint("http://127.0.0.1:" + server.port, "/chat", "", false)
        val executor = Executors.newSingleThreadExecutor()
        Translator(Configuration(Provider.PLAMO), ep, "", suspendSession = {
            if (it == Failure.Auth) stopped.countDown()
        }).use { client ->
            try {
                val result = executor.submit<Failure> {
                    assertThrows(TranslationError::class.java) {
                        client.translateUi(tasks(), identity, generation, 17) { _, _ -> fail("no publication") }
                    }.kind
                }
                assertTrue(stopped.await(5, TimeUnit.SECONDS))
                assertFalse(result.isDone)
                generation.invalidate()
                assertEquals(Failure.Auth, result.get(3, TimeUnit.SECONDS))
            } finally {
                generation.invalidate()
                executor.shutdownNow()
            }
        }
    }
}
