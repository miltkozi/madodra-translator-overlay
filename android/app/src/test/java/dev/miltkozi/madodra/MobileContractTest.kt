package dev.miltkozi.madodra

import java.nio.ByteBuffer
import java.util.concurrent.CancellationException
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import org.json.JSONArray
import org.junit.Assert.*
import org.junit.Test

class MobileContractTest {
    private val ticket = (1L shl 48) + 7
    private val wire = longArrayOf(2, ticket, 1, 3, 4, 500, 600, 1, 8, 9, 10, 11, 1,
        13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 5, 875, 2)

    @Test fun v2MatchesEverySlotAndPreservesWideTicket() {
        assertEquals(Decision(ticket, true, listOf(3, 4, 500, 600), true, Box(8, 9, 10, 11),
            true, Box(13, 14, 15, 16), Box(17, 18, 19, 20), Box(21, 22, 23, 24),
            CoreScene.MENU_POPUP, 875), decodeDecision(wire, CoreMode.AUTO))
        assertEquals(listOf(0, 1, 2), listOf(CoreMode.STORY.id, CoreMode.UI.id, CoreMode.AUTO.id))
        assertEquals(listOf(1, 2, 3, 4, 5, 6, 7), listOf(CoreScene.STORY, CoreScene.BATTLE_COMMAND,
            CoreScene.BATTLE_ACTION, CoreScene.MAP_EXPLORE, CoreScene.MENU_POPUP,
            CoreScene.TRANSITION, CoreScene.UNKNOWN).map { it.id })
        with(JniSchema) { assertEquals(listOf(0, 1, 2, 3, 4, 5), listOf(X, Y, WIDTH, HEIGHT, CONFIDENCE, BOX_SIZE)) }
    }

    @Test fun malformedWireNeverReachesFrameOrOcr() {
        fun invalid(data: LongArray) {
            assertThrows(CoreProtocolError::class.java) { decodeDecision(data, CoreMode.AUTO) }
        }
        for (size in listOf(0, 1, 24, 27, 29)) invalid(wire.copyOf(size))
        for ((slot, value) in listOf(0 to 1L, 0 to 3L, 27 to -1L, 27 to 0L, 27 to 3L, 7 to 2L,
            12 to -1L, 5 to 0L, 25 to 0L, 26 to -2L, 10 to Long.MAX_VALUE))
            invalid(wire.clone().apply { this[slot] = value })
        for (score in listOf(Float.NaN, Float.POSITIVE_INFINITY, -0.1f, 1.1f))
            assertThrows(IllegalArgumentException::class.java) { nativeConfidence(score) }
    }

    @Test fun supersessionBetweenScreenCheckAndCommitCannotWrite() {
        val worker = Executors.newSingleThreadExecutor()
        try {
            for (stop in listOf(true, false)) {
                val id = CaptureGeneration().apply { select(ticket) }
                val checking = CountDownLatch(1)
                val release = CountDownLatch(1)
                val result = worker.submit<Boolean> {
                    id.commit(ticket, {
                        checking.countDown()
                        release.await(3, TimeUnit.SECONDS)
                    }) { fail("stale write") }
                }
                assertTrue(checking.await(3, TimeUnit.SECONDS))
                if (stop) id.invalidate() else id.select(ticket + 1)
                release.countDown()
                assertFalse(result.get(3, TimeUnit.SECONDS))
                assertThrows(CancellationException::class.java) { id.withTicket(ticket) { fail("late submit") } }
            }
        } finally { worker.shutdownNow() }
    }

    @Test fun changedOneShotAndParkedModesDiscardPendingJobs() {
        val id = CaptureGeneration().apply { select(ticket) }
        val watch = FrozenWatch(320, 180, emptyList())
        val original = Luma { _, _ -> 12 }
        val next = Luma { _, _ -> 220 }
        assertFalse(id.commit(ticket, { !watch.changed(null, original, next) }) { fail("stale scan") })
        val label = listOf(Line("label", 20, 20, 40, 20))
        val smallChange = Luma { x, y -> if (x in 28..40 && y in 24..36) 220 else 12 }
        assertFalse(watch.changed(null, original, smallChange))
        assertTrue(watch.changedBeforeCommit(label, null, original, smallChange))
        assertTrue(watch.changedBeforeCommit(label, Box(20, 20, 40, 20), original, smallChange))
        var writes = 0
        assertTrue(id.commit(ticket, { !watch.changed(null, original, original) }) { writes++ })
        assertEquals(1, writes)
        for (mode in Mode.entries) {
            var pending = true
            mode.releaseIfParked { pending = false }
            assertEquals(mode != Mode.HIDDEN && mode != Mode.UI_IDLE, pending)
        }
    }

    @Test fun oneShotRejectsOddColumnsAndEvenOneLowContrastPixelInAnOcrLine() {
        val watch = FrozenWatch(320, 180, emptyList())
        val lines = listOf(Line("label", 20, 20, 40, 20))
        val old = Luma { _, _ -> 0 }
        val odd = Luma { x, y -> if (x in 20..59 && x % 2 == 1 && y in 20..39) 255 else 0 }
        assertFalse(watch.changed(null, old, odd))
        assertTrue(watch.changedBeforeCommit(lines, null, old, odd))

        val before = ScanPixels(ByteBuffer.allocate(1280 * 180), 1280, 4)
        val bytes = ByteBuffer.allocate(1928 * 180)
        val after = ScanPixels(bytes, 1928, 6)
        assertFalse(watch.changedBeforeCommit(lines, null, before, after))
        bytes.put(39 * 1928 + 59 * 6, 1)
        assertEquals(before.at(59, 39), after.at(59, 39))
        assertTrue(watch.changedBeforeCommit(lines, null, before, after))
    }

    @Test fun verifierVetoIsNeverTreatedAsAnEmptyReader() {
        val id = CaptureGeneration().apply { select(ticket) }
        assertFalse(id.commit(ticket, { FrameRead.REJECTED.verifyLatest(true) { true } }) { fail() })
        assertTrue(FrameRead.NO_IMAGE.verifyLatest(true) { error("unexpected image") })
        assertFalse(FrameRead.NO_IMAGE.verifyLatest(false) { true })
        assertFalse(FrameRead.FRESH.verifyLatest(true) { false })
    }

    @Test fun recognizerAndDirectInferenceContainLinkageButPropagateVmErrors() {
        var closed = 0
        val pair = OcrSessions({ AutoCloseable {} }, { _, _ -> }) { _, _ -> AutoCloseable { closed++ } }
        val cause = UnsatisfiedLinkError("infer")
        DetectorSessions(pair, OcrAccelerator.CPU, { error("unexpected") }, {}).use { sessions ->
            val failure = assertThrows(OcrInitException::class.java) { sessions.recognize { throw cause } }
            assertSame(cause, failure.cause)
            assertSame(failure, assertThrows(OcrInitException::class.java) {
                sessions.recognize { error("re-entered failed JNI") }
            })
        }
        assertEquals(2, closed)
        assertSame(cause, assertThrows(OcrInitException::class.java) { nativeInference { throw cause } }.cause)
        assertThrows(OutOfMemoryError::class.java) { nativeInference { throw OutOfMemoryError() } }
    }

    @Test fun untranslatedRowClipsPaintWithoutBeingDrawn() {
        val rows = JSONArray("""[{"text":{"target":"ok"},"placement":[20,30,50,20],
            "erase":[20,30,64,20],"lines":[[20,30,50,20]],"ruby":[]},
            {"text":{"target":""},"placement":[72,30,50,20],
            "erase":[72,30,50,20],"lines":[[72,30,50,20]],"ruby":[]}]""")
        val patches = mutableListOf<Box>()
        val result = readCaptions(rows, 320, 180, true, false, null, { _, _ -> 0 }) { r, _ ->
            patches.add(r)
            null
        }
        assertEquals("ok", result.single().text)
        assertTrue(patches.single().right <= 72)
    }
}
