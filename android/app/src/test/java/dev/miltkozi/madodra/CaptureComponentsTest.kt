package dev.miltkozi.madodra

import org.junit.Assert.*
import org.junit.Test
import java.nio.ByteBuffer
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit

class CaptureComponentsTest {
    @Test fun retainedCopyOwnsPixelsAndTracksShapeAndStride() {
        val saved = RetainedPlane()
        val source = ByteBuffer.wrap(ByteArray(20) { 88 })
        val first = saved.copy(2, 2, 12, 4, source)
        source.put(0, 17)
        assertEquals(88, first.bytes.get(0).toInt())
        assertSame(first, saved.copy(2, 2, 12, 4, source))
        assertEquals(17, first.bytes.get(0).toInt())
        assertNotSame(first, saved.copy(1, 2, 12, 4, source))
        val second = saved.current
        assertNotSame(second, saved.copy(1, 2, 8, 4, source))
        saved.discard()
        assertNull(saved.current)
        assertThrows(IllegalArgumentException::class.java) { saved.copy(2, 2, 16, 4, source) }
        assertNull(saved.current)
    }

    @Test fun markerWaitsTwoFramesAndCannotOutliveGeneration() {
        for (cancelAt in 0..2) {
            val callbacks = ArrayDeque<() -> Unit>()
            val id = CaptureGeneration()
            var observations = 0
            afterPresentation({ id.active }, callbacks::addLast) { observations++ }
            if (cancelAt == 0) id.invalidate()
            callbacks.removeFirst().invoke()
            assertEquals(0, observations)
            if (cancelAt == 1) id.invalidate()
            callbacks.removeFirstOrNull()?.invoke()
            assertEquals(if (cancelAt == 2) 1 else 0, observations)
            assertTrue(callbacks.isEmpty())
        }
    }

    @Test fun queuedOldOrNewGripVetoesEvenWhenFirstPollIsLate() {
        val old = Box(10, 10, 40, 40)
        val moved = Box(90, 10, 40, 40)
        for (visible in listOf(old, moved)) {
            val positions = PillPositions()
            positions.publish(old, old, 0)
            positions.publish(moved, moved, 100)
            positions.publish(moved, moved, 120)
            val plane = Plane(160, 60, 640, 4)
            for (i in gripColors.indices) {
                val x = visible.x + 20
                val y = visible.y + 10 * (i + 1)
                for (dx in -2..2) for (dy in -2..2)
                    plane.bytes.putInt((y + dy) * 640 + (x + dx) * 4, gripColors[i] shl 8)
            }
            assertEquals(visible == moved, gripCaptured(plane, moved, 160, 60))
            for (time in listOf(150L, 600L)) {
                val controls = requireNotNull(positions.forFrame(time))
                assertEquals(old, controls.previousGrip)
                assertFalse(controls.multipleMoves)
                val id = CaptureGeneration()
                assertFalse(acceptLiveFrame(id, controlsCaptured(plane, controls, 160, 60)) {})
                assertFalse(id.active)
            }
            assertNull(positions.forFrame(700)?.previousGrip)
            positions.clear()
            assertNull(controlsCaptured(plane, positions.forFrame(800), 160, 60))
        }
    }

    @Test fun dragMasksEntireSweepAndUncertainLiveFrameCannotBeRechecked() {
        val positions = PillPositions()
        val start = Box(1, 1, 2, 2)
        val middle = Box(4, 4, 2, 2)
        val end = Box(7, 1, 2, 2)
        positions.publish(start, start, 0)
        positions.publish(middle, middle, 100)
        assertEquals(start.union(middle), positions.forFrame(110)?.mask)
        positions.publish(end, end, 140)
        val drag = requireNotNull(positions.forFrame(200))
        assertTrue(drag.multipleMoves)
        assertEquals(Box(1, 1, 8, 5), drag.mask)
        val saved = RetainedPlane()
        val source = ByteBuffer.wrap(ByteArray(320) { 127 })
        val frame = saved.copy(10, 8, 40, 4, source)
        frame.maskHybrid(Box(0, 0, 10, 1), drag.mask, 10, 8)
        for (y in 1..5) for (x in 1..8) assertEquals(0, frame.bytes.getInt(y * 40 + x * 4))
        assertEquals(127, frame.bytes.get(40).toInt())
        saved.skip()
        assertNull(saved.current)
        assertTrue(requireNotNull(positions.forFrame(390)).multipleMoves)
        val settled = requireNotNull(positions.forFrame(400))
        assertFalse(settled.multipleMoves)
        assertEquals(end, settled.mask)
        assertSame(frame, saved.copy(10, 8, 40, 4, source))
        assertEquals(127, frame.bytes.get(44).toInt())
    }

    @Test fun firstPostDragPopupSurvivesWithoutAnyFurtherProducerFrames() {
        val positions = PillPositions()
        val saved = RetainedPlane()
        val menu = ByteBuffer.allocate(240 * 100 * 4)
        val cadence = LiveCadence(Mode.AUTO)
        val state = Decision(0, false, emptyList(), ui = true)
        val original = saved.copy(240, 100, 960, 4, menu)
        assertTrue(cadence.shouldIngest(true, 7, false, original))
        cadence.observe(state, 0)
        assertEquals(400L, cadence.delay(0, 2000))
        for (i in 0..2) {
            val bounds = Box(10 + 70 * i, 10, 40, 40)
            positions.publish(bounds, bounds, 2000L + i * 50L)
        }
        // Last move at 2100, settled at 2350. Just one new frame is produced.
        for (x in 90..130) for (y in 68..88) menu.putInt(960 * y + 4 * x, 0x3388ddff)
        val popup = saved.copy(240, 100, 960, 4, menu)
        val controls = requireNotNull(positions.forFrame(2800, capturedAt = 2450))
        assertEquals(false, controlsCaptured(popup, controls, 240, 100))
        assertFalse(controls.recapture)
        if (controls.multipleMoves) saved.skip()
        assertSame(popup, saved.current)
        assertTrue(cadence.shouldIngest(true, 7, false, saved.current))
        cadence.observe(state, 2800)
        assertEquals(300L, cadence.delay(0, 2800))
        repeat(2) {
            assertTrue(cadence.shouldIngest(false, 7, false, saved.current))
            assertEquals(0x3388ddff, requireNotNull(saved.current).bytes.getInt(960 * 68 + 4 * 90))
        }
        assertFalse(cadence.shouldIngest(false, 7, false, saved.current))
    }

    @Test fun skippedPopupFollowedByEmptyPollsRefreshesOnceAtSettlement() {
        val positions = PillPositions()
        for (i in 0..2) {
            val bounds = Box(10 + 70 * i, 10, 40, 40)
            positions.publish(bounds, bounds, 2000L + i * 50L)
        }
        val refreshes = mutableListOf<Long>()
        fun poll(now: Long, image: Long?): Long {
            if (image != null) {
                val frame = requireNotNull(positions.forFrame(now, image, live = true))
                assertTrue(frame.multipleMoves)
                assertFalse(frame.recapture)
            }
            return positions.nextPoll(now, 400) { refreshes.add(now) }
        }
        assertEquals(100L, poll(2250, 2250))
        assertEquals(1L, poll(2349, null))
        assertTrue(refreshes.isEmpty())
        assertEquals(100L, poll(2350, null))
        assertEquals(400L, poll(2450, null))
        assertEquals(400L, poll(2850, null))
        assertEquals(listOf(2350L), refreshes)
        assertFalse(requireNotNull(positions.forFrame(2900, 2890, live = true)).multipleMoves)
    }

    @Test fun laterMoveExtendsRecoveryAndCleanFrameSupersedesRefresh() {
        val positions = PillPositions()
        for (i in 0..2) {
            val bounds = Box(10 + 70 * i, 10, 40, 40)
            positions.publish(bounds, bounds, 2000L + i * 50L)
        }
        positions.forFrame(2250, 2250, live = true)
        val moved = Box(220, 10, 40, 40)
        positions.publish(moved, moved, 2300)
        assertEquals(200L, positions.nextPoll(2350, 400) { fail() })
        assertFalse(requireNotNull(positions.forFrame(2551, 2550, live = true)).multipleMoves)
        assertEquals(400L, positions.nextPoll(2551, 400) { fail() })
        positions.clear()
        assertEquals(400L, positions.nextPoll(3000, 400) { fail() })
    }

    @Test fun uncertainFrameAfterSettlingRequiresCleanReaderButActiveDragDoesNot() {
        for (stamp in listOf(0L, 349L, 601L)) {
            val positions = PillPositions()
            for (i in 0..2) {
                val bounds = Box(10 + 50 * i, 10, 40, 40)
                positions.publish(bounds, bounds, 50L * i)
            }
            val moving = requireNotNull(positions.forFrame(200, 180))
            assertTrue(moving.multipleMoves)
            assertFalse(moving.recapture)
            val queued = requireNotNull(positions.forFrame(600, stamp))
            assertTrue(queued.multipleMoves)
            assertTrue(queued.recapture)
            assertFalse(requireNotNull(positions.forFrame(700)).multipleMoves)
        }
    }

    @Test fun gripVetoCancelsBeforeRevocationAndCannotRevokeANewProof() {
        val state = CaptureState()
        state.beginSession(35, true, 800, 480)
        state.beginProbe(0)
        state.finishProbe(ProbeResult(ProbeReason.OK))
        val proof = state.proofEpoch
        for (captured in listOf(false, true, null)) {
            val id = CaptureGeneration()
            id.select(42)
            var revoked = false
            assertEquals(captured == false, acceptLiveFrame(id, captured) {
                assertFalse(id.valid(42))
                revoked = true
            })
            assertEquals(captured != false, revoked)
            assertEquals(captured == false, id.valid(42))
        }
        state.configurationChanged(800, 480, 2)
        state.beginProbe(100)
        state.finishProbe(ProbeResult(ProbeReason.OK))
        assertFalse(state.revoke(proof))
        assertTrue(state.live)
    }

    @Test fun drainQueuesCloseAfterSubmittedWorkEvenIfStillBusy() {
        val jobs = Executors.newSingleThreadExecutor()
        val gate = CountDownLatch(1)
        val events = mutableListOf<String>()
        try {
            jobs.execute { gate.await(); events.add("ocr") }
            jobs.execute { events.add("translation") }
            jobs.drainWorker(afterClose = { events.add("quit") }) { events.add("close") }
            assertTrue(jobs.isShutdown)
            assertTrue(events.isEmpty())
            gate.countDown()
            assertTrue(jobs.awaitTermination(5, TimeUnit.SECONDS))
            assertEquals(listOf("ocr", "translation", "close", "quit"), events)
        } finally {
            gate.countDown()
            jobs.shutdownNow()
        }
    }

    @Test fun hybridMasksSubtitleAndFittedPillBeforeRetainedRechecks() {
        val frame = Plane(8, 6, 36, 4)
        frame.copy(ByteBuffer.wrap(ByteArray(212) { 127 }))
        frame.maskHybrid(Box(1, 1, 6, 1), Box(0, 6, 4, 2), 16, 8)
        for (y in 0 until 6) for (x in 0 until 8) {
            val masked = (y == 1 && x in 1..6) || (y == 4 && x < 2)
            assertEquals(if (masked) 0 else 127, frame.bytes.get(y * 36 + x * 4).toInt())
        }
        assertEquals(0, frame.bytes.position())
    }
}
