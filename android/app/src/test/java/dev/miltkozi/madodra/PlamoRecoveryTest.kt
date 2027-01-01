package dev.miltkozi.madodra

import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test
import java.util.concurrent.CancellationException
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

class PlamoRecoveryTest {
    private fun result(error: String = "") =
        PlamoResult("번역".utf8(), "Hexagon HTP NPU", 0, 1, 2, 3, 4, false, error)

    private fun translator(infer: (CaptureGeneration, Long) -> PlamoResult): Translator {
        val local = object : LocalTranslation {
            override fun preload(generation: CaptureGeneration) {}
            override fun close() {}
            override fun translate(task: JSONObject, generation: CaptureGeneration, ticket: Long) =
                infer(generation, ticket)
        }
        return Translator(Configuration(Provider.ON_DEVICE), Endpoint("", "/translate", "/benchmark", false), "",
            local = local)
    }

    private fun tasks() = JSONArray().put(JSONObject().put("index", 0).put("input", "魔法少女"))

    @Test fun trimDuringFirstUiOrHudCallSchedulesRetryOnUnchangedScreen() {
        for (identity in listOf(listOf("screen"), listOf("魔法少女"))) {
            val g = CaptureGeneration()
            g.select(7)
            var attempts = 0
            translator { id, ticket ->
                val request = InferenceRequest()
                id.local(ticket, request::cancel) {
                    if (++attempts == 1) id.trimLocal()
                    request.checkActive()
                    result()
                }
            }.use { backend ->
                var delay = 0L
                var published = false
                assertNull(backend.translateUi(tasks(), identity, g, 7, retry = { ms, attempted ->
                    delay = ms
                    assertFalse(attempted)
                }) { values, status ->
                    assertTrue(values.isEmpty())
                    assertEquals(UiStatus.PARTIAL, status)
                    assertTrue(delay in 1L..3000L)
                    published = true
                })
                assertTrue(published)
                assertTrue(g.valid(7))
                backend.trim()
                g.resumeLocal()
                backend.translateUi(tasks(), identity, g, 7, retry = { _, _ -> fail() }) { values, status ->
                    assertEquals(UiStatus.COMPLETE, status)
                    assertEquals("번역", values.single().bytes.strictText())
                }
                assertEquals(2, attempts)
            }
        }
    }

    @Test fun staleCancellationStillDiscardsUiBatch() {
        translator { id, _ ->
            id.invalidate()
            throw CancellationException()
        }.use { backend ->
            assertThrows(CancellationException::class.java) {
                backend.translateUi(tasks(), listOf("screen"), CaptureGeneration(), 0,
                    retry = { _, _ -> fail() }) { _, _ -> fail() }
            }
        }
    }

    // Model an uninterruptible native wait. Only the simulated process death releases it.
    private fun blockUntilReleased(latch: CountDownLatch) {
        while (true) {
            try { latch.await(); return } catch (_: InterruptedException) { /* DSP still waiting */ }
        }
    }

    @Test(timeout = 5000) fun hungInferenceTriggersWatchdogThenOneCpuRetryAndStaysOnCpu() {
        val death = CountDownLatch(1)
        val entered = CountDownLatch(1)
        val modes = mutableListOf<Boolean>()
        val session = InferenceSession(OnDeviceAccel.AUTO)
        var disconnected = 0
        PlamoCalls { death.countDown() }.use { hung ->
            try {
                repeat(2) {
                    session.run(InferenceRequest(), { disconnected++ }) { automatic ->
                        modes.add(automatic)
                        if (automatic) hung.call(300) {
                            entered.countDown()
                            blockUntilReleased(death)
                        }
                        result()
                    }
                }
                assertEquals(0L, entered.count)
                assertEquals(0L, death.count)
                assertEquals(1, disconnected)
                assertEquals(listOf(true, false, false), modes)
            } finally { death.countDown() }
        }
    }

    @Test(timeout = 5000) fun clientDeadlineBoundsUnresponsiveBinderEvenWithoutServiceWatchdog() {
        val release = CountDownLatch(1)
        try {
            PlamoCalls().use { client ->
                assertThrows(InferenceLost::class.java) {
                    client.call(200) { blockUntilReleased(release) }
                }
                assertEquals(1L, release.count)
            }
        } finally { release.countDown() }
    }

    @Test(timeout = 5000) fun unbindAndDestroyCancelOnceAndUnloadBeforeNextSession() {
        val events = java.util.Collections.synchronizedList(mutableListOf<String>())
        PlamoCalls().use { calls ->
            val cleanup = PlamoCleanup(calls, { events.add("cancel") }, { events.add("unload") })
            cleanup.checkBound()
            cleanup.finish()
            cleanup.finish()
            assertThrows(IllegalStateException::class.java) { cleanup.checkBound() }
            calls.call(1000) { events.add("rebind") }
            assertEquals(listOf("cancel", "unload", "rebind"), events.toList())
        }
    }

    @Test(timeout = 5000) fun finalCleanupBoundsHungUnload() {
        val death = CountDownLatch(1)
        val entered = CountDownLatch(1)
        PlamoCalls { death.countDown() }.use { calls ->
            try {
                val cleanup = PlamoCleanup(calls, {}, {
                    entered.countDown()
                    blockUntilReleased(death)
                }, timeoutMs = 300)
                cleanup.finish()
                assertTrue(entered.await(1, TimeUnit.SECONDS))
                assertTrue(death.await(2, TimeUnit.SECONDS))
            } finally { death.countDown() }
        }
    }

    @Test(timeout = 5000) fun unbindDeadlineIncludesTimeQueuedBehindHungInference() {
        val death = CountDownLatch(1)
        val entered = CountDownLatch(1)
        val cancelled = CountDownLatch(1)
        val finished = CountDownLatch(1)
        PlamoCalls { death.countDown() }.use { calls ->
            try {
                kotlin.concurrent.thread(isDaemon = true) {
                    try {
                        calls.call(4000) {
                            entered.countDown()
                            blockUntilReleased(death)
                        }
                    } finally { finished.countDown() }
                }
                assertTrue(entered.await(1, TimeUnit.SECONDS))
                val cleanup = PlamoCleanup(calls, { cancelled.countDown() }, {}, timeoutMs = 200)
                cleanup.finish()
                assertEquals(0L, cancelled.count)
                assertTrue(death.await(1, TimeUnit.SECONDS))
                assertTrue(finished.await(1, TimeUnit.SECONDS))
            } finally { death.countDown() }
        }
    }

    @Test fun truncatedTextCannotReachHistoryOrUiCacheOrForceCpuFallback() {
        val session = InferenceSession(OnDeviceAccel.AUTO)
        var calls = 0
        translator { _, _ ->
            session.run(InferenceRequest(), { fail() }) { auto ->
                assertTrue(auto)
                calls++
                result(error = "truncated")
            }
        }.use { backend ->
            val g = CaptureGeneration()
            val failure = assertThrows(TranslationError::class.java) {
                backend.translateBatch(tasks(), g, 0) { fail("Published an incomplete story turn") }
            }
            assertEquals(Failure.Input, failure.kind)
            val partial = backend.translateUi(tasks(), listOf("screen"), g, 0) { values, status ->
                assertEquals(UiStatus.PARTIAL, status)
                assertTrue(values.isEmpty())
            }
            assertEquals(Failure.Input, partial?.kind)
            assertEquals(2, calls)
        }
    }

    @Test fun diagnosticsFollowDownloadAndCorruptModelRemoval() {
        fun display(installed: Boolean, state: ModelTransfer.State, supported: Boolean = true) =
            modelDiagnostic(supported, installed, state, OnDeviceModelSpec.DEFAULT, OnDeviceAccel.AUTO)
        val downloading = display(false, ModelTransfer.State(true, 52))
        assertFalse(downloading.canBenchmark)
        assertTrue(downloading.status.contains("52%"))
        val ready = display(true, ModelTransfer.State())
        assertTrue(ready.canBenchmark)
        assertTrue(ready.status.contains("설치됨"))
        val removed = display(false, ModelTransfer.State(message = Failure.ModelDamaged.description))
        assertFalse(removed.canBenchmark)
        assertTrue(removed.status.contains("다시 다운로드"))
        assertFalse(display(true, ModelTransfer.State(), supported = false).canBenchmark)
    }

    @Test fun unsavedPrivacyChoicesKeepSavedTransmissionModeVisible() {
        val draft = privacyNotice(Provider.PLAMO, Provider.ON_DEVICE)
        assertTrue(draft.lineSequence().first().contains("서버로 보냅니다"))
        assertTrue(draft.contains("저장하고 새로 공유하면 기기 안에서 오프라인"))
        assertTrue(draft.contains("진행 중인 공유 방식은 바뀌지 않습니다"))
        val reverse = privacyNotice(Provider.ON_DEVICE, Provider.GOOGLE)
        assertTrue(reverse.lineSequence().first().contains("오프라인"))
        assertTrue(reverse.contains("저장하고 새로 공유하면 인식한 글자"))
        assertFalse(privacyNotice(Provider.ON_DEVICE, Provider.ON_DEVICE).contains("서버로"))
    }
}
