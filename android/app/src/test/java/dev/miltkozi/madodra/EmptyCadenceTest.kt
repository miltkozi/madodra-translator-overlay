package dev.miltkozi.madodra

import java.nio.ByteBuffer
import org.junit.Assert.*
import org.junit.Test

class EmptyCadenceTest {
    private val cadence = LiveCadence(Mode.AUTO)
    private val frame = Plane(64, 32, 256, 4)
    private val pixels = ByteBuffer.allocateDirect(frame.row * frame.h)
    private val ui = Decision(0, false, emptyList(), true)

    init { frame.copy(pixels) }

    private fun read(ticket: Long, time: Long, captions: Int = 0) {
        val request = ui.copy(ticket = ticket)
        cadence.observe(request, time)
        cadence.started(request, frame, time)
        cadence.result(ticket, captions)
        cadence.published()
    }

    private fun poll(time: Long, fresh: Boolean = false, current: Long = 0): Boolean {
        if (fresh) frame.copy(pixels)
        return cadence.shouldIngest(fresh, current, false, frame, time)
    }

    @Test fun untranslatedHeadingKeepsRetainedPollsThroughVerificationOnly() {
        read(1, 0, captions = 0)
        for (time in 0L..900L step 300) assertTrue(poll(time, current = 1))
        assertFalse(poll(1200, current = 1))
        pixels.put(0, 1)
        frame.copy(pixels)
        read(2, 1500)
        assertTrue(poll(1501, fresh = true, current = 2))
        for (time in 1800L..2400L step 300) assertTrue(poll(time, current = 2))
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
        cadence.observe(ui.copy(clear = true), 1100)
        assertEquals(200L, cadence.delay(0, 1100))
        assertTrue(poll(1300))
        pixels.put(0, 0)
        assertTrue(poll(1400, fresh = true))
        cadence.observe(ui.copy(clear = true), 1400)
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
        cadence.observe(ui.copy(clear = true), 1602)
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
