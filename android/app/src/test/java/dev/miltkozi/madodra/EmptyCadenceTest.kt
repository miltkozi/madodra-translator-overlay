package dev.miltkozi.madodra

import java.nio.ByteBuffer
import java.util.concurrent.Semaphore
import org.junit.Assert.*
import org.junit.Test

class EmptyCadenceTest {
    private val cadence = LiveCadence(Mode.AUTO)
    private val frame = Plane(64, 32, 256, 4)
    private val pixels = ByteBuffer.allocateDirect(frame.row * frame.h)
    private val ui = Decision(0, false, emptyList(), true)

    init { frame.copy(pixels) }

    @Test fun partialAndFailedJobsKeepObservingMotionDuringRetryDelay() {
        read(1, 0, captions = 9, dueAt = 900)
        assertEquals(300L, cadence.delay(0, 0))
        pixels.put(0, 1)
        assertTrue(poll(300, fresh = true, current = 1))
        cadence.observe(ui.copy(clear = true, ui = false), 300)
        assertFalse(cadence.ui)
        assertTrue(cadence.allowOcr(300))
        assertEquals(160L, cadence.delay(0, 300))

        cadence.deferOcr(400)
        assertFalse(cadence.allowOcr(560))
        assertTrue(poll(560, fresh = true))
        assertFalse(cadence.retryDue(1399))
        assertTrue(cadence.retryDue(1400))
    }

    @Test fun batchPublicationAdvancesAnAlreadyQueuedThermalPollExactlyOnce() {
        var now = 0L
        var runs = 0
        val queued = mutableMapOf<Runnable, Long>()
        val polls = PendingPoll({ task, delay -> assertNull(queued.put(task, now + delay)) },
            { task -> assertNotNull(queued.remove(task)) })
        val live = LiveCadence(Mode.AUTO) { polls.advance(now, it) }
        val request = ui.copy(ticket = 7)
        live.observe(request, now)
        live.started(request, frame, now)
        polls.schedule(now, live.delay(3, now)) { runs++ }
        assertEquals(1000L, queued.values.single())
        now = 200
        live.result(6, 0, 500)
        assertEquals(1000L, queued.values.single())
        live.result(7, 0, 900)
        live.published()
        polls.advance(now, -1)
        polls.advance(now, 950)
        assertEquals(900L, queued.values.single())
        val task = queued.keys.single()
        queued.remove(task)
        task.run()
        assertEquals(1, runs)
        now = 910
        polls.advance(now, 900)
        assertTrue(queued.isEmpty())
        polls.schedule(now, 1000) { runs++ }
        now = 920
        polls.advance(now, 915)
        assertEquals(920L, queued.values.single())
        polls.cancel()
        assertTrue(queued.isEmpty())
    }

    @Test fun overdueVerificationWakesImmediatelyWhenBusyBitmapSlotIsReleased() {
        var now = 0L
        val slot = Semaphore(1)
        slot.acquire()
        val queued = mutableMapOf<Runnable, Long>()
        val polls = PendingPoll({ task, delay -> assertNull(queued.put(task, now + delay)) },
            { task -> assertNotNull(queued.remove(task)) })
        val live = LiveCadence(Mode.AUTO) { polls.advance(now, it) }
        val request = ui.copy(ticket = 7)
        live.observe(request, now)
        live.started(request, frame, now)
        var verified = false
        fun poll() {
            assertTrue(live.shouldIngest(false, 7, false, frame, now))
            if (slot.tryAcquire()) {
                verified = true
                live.observe(ui.copy(ticket = 8), now)
            } else {
                live.observe(ui.copy(nextDueMs = 0), now)
                polls.schedule(now, live.delay(3, now), ::poll)
            }
        }
        fun runDue() {
            val task = queued.keys.single()
            assertEquals(now, queued.remove(task))
            task.run()
        }
        polls.schedule(now, live.delay(3, now), ::poll)
        assertEquals(1000L, queued.values.single())
        now = 930
        live.result(7, 0, dueAt = 900)
        live.published()
        runDue() // Overdue publication beat the worker's release.
        assertFalse(verified)
        assertEquals(1930L, queued.values.single())
        now = 931
        slot.release()
        live.slotReleased()
        runDue()
        assertTrue(verified)
        assertTrue(queued.isEmpty())
    }

    private fun read(ticket: Long, time: Long, captions: Int = 0, dueAt: Long = -1) {
        val request = ui.copy(ticket = ticket)
        cadence.observe(request, time)
        cadence.started(request, frame, time)
        cadence.result(ticket, captions, dueAt)
        cadence.published()
    }

    private fun poll(time: Long, fresh: Boolean = false, current: Long = 0): Boolean {
        if (fresh) frame.copy(pixels)
        return cadence.shouldIngest(fresh, current, false, frame, time)
    }

    @Test fun untranslatedHeadingKeepsRetainedPollsThroughVerificationOnly() {
        read(1, 0, dueAt = 900)
        assertTrue(poll(0, current = 1))
        assertTrue(poll(300, current = 1))
        assertFalse(poll(600, current = 1))
        assertTrue(poll(900, current = 1))
        read(2, 900)
        repeat(2) { assertTrue(poll(1200L + it * 300, current = 2)) }
        assertFalse(poll(1800, current = 2))
    }

    @Test fun transientReturnToSameEmptyScreenStillVerifiesAfterTwoRetainedPolls() {
        read(1, 400, dueAt = 1300)
        assertTrue(poll(1300, current = 1))
        read(2, 1300)
        pixels.put(0, 1)
        assertTrue(poll(1500, fresh = true))
        cadence.observe(ui.copy(clear = true, nextDueMs = 700), 1500)
        pixels.put(0, 0)
        assertTrue(poll(1700, fresh = true))
        cadence.observe(ui.copy(clear = true, nextDueMs = 500), 1700)
        assertFalse(poll(2200))
        assertTrue(poll(2500))
        read(3, 2500, dueAt = 3400)
        assertTrue(poll(2800, current = 3))
        assertTrue(poll(3100, current = 3))
        assertFalse(poll(3399, current = 3))
        assertEquals(1L, cadence.delay(0, 3399))
        assertTrue(poll(3400, current = 3))
    }

    @Test fun onlyRepeatedEmptyAutoUiDefersRetainedTriggerAndCapsAt1800() {
        read(1, 0)
        assertTrue(poll(900))
        read(2, 900)
        assertFalse(poll(2099))
        assertTrue(poll(2100))
        read(3, 2100)
        assertFalse(poll(3599, fresh = true))
        assertTrue(poll(3600))
        read(4, 3600)
        assertFalse(poll(5399))
        assertTrue(poll(5400))
        read(5, 5400)
        assertTrue(poll(7200))
        assertEquals(0, frame.bytes.position())
        assertEquals(frame.bytes.capacity(), frame.bytes.limit())
    }

    @Test fun clearRestartsNativeSettleAndOnlyReturningToKnownEmptyCanDefer() {
        read(1, 0)
        read(2, 1000)
        pixels.put(0, 1)
        assertTrue(poll(1100, fresh = true))
        cadence.observe(ui.copy(clear = true, nextDueMs = 400), 1100)
        assertEquals(200L, cadence.delay(0, 1100))
        assertTrue(poll(1300))
        pixels.put(0, 0)
        assertTrue(poll(1400, fresh = true))
        cadence.observe(ui.copy(clear = true, nextDueMs = 400), 1400)
        assertTrue(poll(1600))
        assertFalse(poll(1800))
        assertTrue(poll(2200))
    }

    @Test fun oneChangedPixelAndPopupWatchBypassTheGateImmediately() {
        read(1, 0)
        read(2, 1000)
        assertTrue(poll(1200, current = 2))
        assertTrue(poll(1400, current = 2))
        assertFalse(poll(1600))
        pixels.put(pixels.capacity() - 2, 1)
        assertTrue(poll(1601, fresh = true))
        assertTrue(poll(1602))
        cadence.observe(ui.copy(clear = true, nextDueMs = 400), 1602)
        assertTrue(poll(2002))
    }

    @Test fun nonemptyRetryAndRouteChangesResetStreakAndRejectStaleResults() {
        read(1, 0)
        read(2, 1000)
        assertFalse(poll(2000))
        read(3, 2200, captions = 1)
        read(4, 3200)
        assertTrue(poll(4200))
        read(5, 4200)
        assertTrue(cadence.shouldIngest(false, 0, true, frame, 4300))
        assertTrue(poll(4400))
        for (crop in listOf(null, Box(0, 20, 64, 12))) {
            read(6, 5000)
            read(7, 6000)
            assertFalse(poll(7000))
            cadence.observe(ui.copy(ui = false, crop = crop), 7000)
            cadence.result(7, 0)
            assertTrue(poll(7001))
            assertEquals(160L, cadence.delay(0, 7001))
            cadence.observe(ui, 7002)
            assertTrue(poll(7002))
        }
    }

    @Test fun battleBypassesEmptyMenusWhileRespectingThermalsAndErrorCooldown() {
        read(1, 0)
        read(2, 1000)
        assertFalse(poll(2000))
        for (battle in listOf(ui.copy(scene = CoreScene.BATTLE_ACTION), ui.copy(scene = CoreScene.BATTLE_COMMAND),
            ui.copy(scene = CoreScene.BATTLE_ACTION, hudChanged = true), ui.copy(cropKind = CropKind.BATTLE))) {
            cadence.observe(battle, 2000)
            repeat(5) { assertTrue(poll(2001, current = 7)) }
            assertEquals(listOf(160L, 250L, 400L, 1000L), (0..3).map { cadence.delay(it, 6000) })
        }
        cadence.deferOcr(6000)
        assertFalse(cadence.allowOcr(6500))
        assertTrue(poll(6500))
        cadence.observe(ui.copy(clear = true), 7000)
        assertEquals(300L, cadence.delay(0, 7000))
    }

    @Test fun cancelledBattleJobsCannotBypassThermalPollingAt135msIntervals() {
        val battle = ui.copy(scene = CoreScene.BATTLE_ACTION)
        for (thermal in 0..3) {
            val period = listOf(160L, 250L, 400L, 1000L)[thermal]
            var now = 0L
            val queued = mutableMapOf<Runnable, Long>()
            val polls = PendingPoll({ task, delay -> assertNull(queued.put(task, now + delay)) },
                { task -> assertNotNull(queued.remove(task)) })
            val live = LiveCadence(Mode.AUTO) { polls.advance(now, it) }
            val starts = mutableListOf<Long>()
            for (slot in 1L..5L) {
                now = (slot - 1) * 135
                assertTrue(live.shouldIngest(true, 0, false, frame, now))
                if (!live.allowOcr(now, thermal)) continue
                starts.add(now)
                val job = battle.copy(ticket = slot, cropKind = CropKind.BATTLE)
                live.observe(job, now)
                live.started(job, frame, now)
                polls.schedule(now, live.delay(thermal, now)) {}
                now += 135
                live.observe(battle.copy(cancelledTicket = slot), now)
                live.slotReleased()
                assertEquals(starts.last() + period, queued.values.single())
                assertFalse(live.allowOcr(starts.last() + period - 1))
                assertTrue(live.allowOcr(starts.last() + period))
            }
            assertTrue(starts.zipWithNext().all { (a, b) -> b - a >= period })
            if (thermal == 3) assertEquals(listOf(0L), starts)
        }
    }

    @Test fun modalDuringBattleVerificationPreservesThermalDeadlineAcrossRoutes() {
        val wake = mutableListOf<Long>()
        val live = LiveCadence(Mode.AUTO) { wake.add(it) }
        val battle = ui.copy(scene = CoreScene.BATTLE_ACTION)
        val modal = ui.copy(scene = CoreScene.MENU_POPUP, clear = true, nextDueMs = 400)
        val starts = mutableListOf<Long>()
        for (now in listOf(10000L, 10535L, 11070L)) {
            if (live.allowOcr(now, 3)) {
                val job = battle.copy(ticket = now, cropKind = CropKind.BATTLE)
                live.observe(job, now)
                live.started(job, frame, now)
                starts.add(now)
                live.observe(modal, now + 135)
                live.slotReleased(3)
                assertTrue(live.shouldIngest(true, 0, false, frame, now + 535))
            } else {
                live.observe(battle, now)
                assertEquals(465L, live.delay(3, now))
                assertFalse(live.allowOcr(10999, 3))
                assertTrue(live.allowOcr(11000, 3))
            }
        }
        assertEquals(listOf(10000L, 11070L), starts)
        assertEquals(listOf(11000L, 12070L), wake)
    }

    @Test fun battleReleaseRechecksCurrentThermalAndFailureCooldown() {
        val wake = mutableListOf<Long>()
        val live = LiveCadence(Mode.AUTO) { wake.add(it) }
        val battle = ui.copy(scene = CoreScene.BATTLE_COMMAND)
        val job = battle.copy(ticket = 8, cropKind = CropKind.BATTLE)
        live.observe(job, 100)
        live.started(job, frame, 100)
        assertEquals(160L, live.delay(0, 100))
        live.observe(battle.copy(cancelledTicket = 8), 235)
        live.slotReleased(3)
        live.slotReleased(3)
        assertEquals(listOf(1100L), wake)
        assertFalse(live.allowOcr(260))
        assertEquals(840L, live.delay(3, 260))
        live.deferOcr(300)
        assertFalse(live.allowOcr(1100, 3))
        assertTrue(live.allowOcr(1300, 3))
    }

    @Test fun manualAndStoryModesNeverBackOffOcr() {
        for (mode in listOf(Mode.SCAN_PENDING, Mode.STORY)) {
            val other = LiveCadence(mode)
            for (ticket in 1L..3L) {
                val request = ui.copy(ticket = ticket)
                other.observe(request, ticket * 1000)
                other.started(request, frame, ticket * 1000)
                other.result(ticket, 0)
                assertTrue(other.shouldIngest(false, 0, false, frame, ticket * 1000 + 100))
            }
        }
    }
}
