package dev.miltkozi.madodra

import android.graphics.Bitmap
import org.junit.Assert.*
import org.junit.Test
import java.nio.ByteBuffer
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.Semaphore
import java.util.concurrent.TimeUnit

class OcrBuffersTest {
    private class DelayedOcr : OcrEngine {
        val pending = ArrayDeque<() -> Unit>()
        override fun whenIdle(action: () -> Unit) { pending.addLast(action) }
        override fun recognize(bitmap: Bitmap): List<Line> = error("not used")
        override fun close() = Unit
    }

    private val recycled = mutableListOf<Any>()
    private val pool = ImagePool({ _, _ -> Any() }, { recycled.add(it) })

    @Test fun sameSizeReusesAndEitherDimensionEvictsExactlyOnce() {
        val first = pool.acquire(16, 9)
        pool.release(first)
        assertSame(first, pool.acquire(16, 9))
        pool.release(first)
        val wider = pool.acquire(17, 9)
        assertNotSame(first, wider)
        pool.release(wider)
        val taller = pool.acquire(17, 10)
        assertEquals(listOf(first, wider), recycled)
        pool.release(taller)
        pool.discard()
        pool.discard()
        assertEquals(listOf(first, wider, taller), recycled)
    }

    @Test fun timeoutHoldsImageAndPermitThroughWorkerDrain() {
        val engine = DelayedOcr()
        val slot = Semaphore(1)
        val image = pool.acquire(8, 8)
        slot.acquire()
        pool.releaseWhenIdle(image, engine, slot::release)
        pool.discard()
        assertFalse(slot.tryAcquire())
        assertThrows(IllegalStateException::class.java) { pool.acquire(8, 8) }
        assertThrows(IllegalStateException::class.java) { pool.acquire(16, 9) }
        assertTrue(recycled.isEmpty())
        engine.pending.removeFirst().invoke()
        assertEquals(1, slot.availablePermits())
        assertEquals(listOf(image), recycled)
        assertNotSame(image, pool.acquire(8, 8))
    }

    @Test fun pairedInputsSurviveCancellationResizeAndDrainUntilAsyncCompletion() {
        val scaled = ImagePool({ _, _ -> Any() }, { recycled.add(it) })
        val engine = DelayedOcr()
        val slot = Semaphore(1)
        val id = CaptureGeneration().apply { select(7) }
        val worker = Executors.newSingleThreadExecutor()
        val callbacks = Executors.newSingleThreadExecutor()
        val processing = CountDownLatch(1)
        val cancel = CountDownLatch(1)
        val quit = CountDownLatch(1)
        try {
            val capture = pool.acquire(40, 10)
            slot.acquire()
            val result = worker.submit<Any> {
                val subtitle = scaled.acquire(80, 256)
                processing.countDown()
                check(cancel.await(5, TimeUnit.SECONDS))
                check(!id.valid(7))
                scaled.releaseWhenIdle(subtitle, engine)
                pool.releaseWhenIdle(capture, engine, slot::release)
                subtitle
            }
            assertTrue(processing.await(5, TimeUnit.SECONDS))
            id.invalidate()
            pool.discard()
            scaled.discard()
            worker.drainWorker(quit::countDown) {
                pool.discard()
                scaled.discard()
            }
            assertEquals(1L, quit.count)
            assertThrows(IllegalStateException::class.java) { pool.acquire(60, 20) }
            assertThrows(IllegalStateException::class.java) { scaled.acquire(120, 256) }
            cancel.countDown()
            val subtitle = result.get(5, TimeUnit.SECONDS)
            assertTrue(worker.awaitTermination(5, TimeUnit.SECONDS))
            assertEquals(0L, quit.count)
            assertTrue(recycled.isEmpty())
            assertFalse(slot.tryAcquire())
            callbacks.submit { engine.pending.removeFirst().invoke() }.get(5, TimeUnit.SECONDS)
            assertEquals(listOf(subtitle), recycled)
            assertFalse(slot.tryAcquire())
            callbacks.submit { engine.pending.removeFirst().invoke() }.get(5, TimeUnit.SECONDS)
            assertEquals(listOf(subtitle, capture), recycled)
            assertEquals(1, slot.availablePermits())
            assertNotSame(capture, pool.acquire(60, 20))
            assertNotSame(subtitle, scaled.acquire(120, 256))
        } finally {
            cancel.countDown()
            worker.shutdownNow()
            callbacks.shutdownNow()
        }
    }

    @Test fun copyFailureAndQueueRejectionReturnImageAndPermit() {
        val slot = Semaphore(1)
        val first = pool.acquire(2, 2)
        pool.release(first)
        assertThrows(IllegalStateException::class.java) {
            slot.handoff({ pool.acquire(2, 2) { error("copy") } }, pool::release) { fail() }
        }
        assertEquals(1, slot.availablePermits())
        assertThrows(RejectedExecutionException::class.java) {
            slot.handoff({ pool.acquire(2, 2) }, pool::release) { throw RejectedExecutionException() }
        }
        assertEquals(1, slot.availablePermits())
        assertSame(first, pool.acquire(2, 2))
        val engine = DelayedOcr()
        pool.releaseWhenIdle(first, engine)
        assertThrows(IllegalStateException::class.java) { pool.acquire(2, 2) }
        engine.pending.removeFirst().invoke()
        assertSame(first, pool.acquire(2, 2))
        assertTrue(recycled.isEmpty())
    }

    @Test fun reusedStripIgnoresStaleTail() {
        val scratch = PixelScratch()
        val large = scratch.get(1178 * 80)
        large.fill(-1)
        val strip = Box(10, 20, 100, 2)
        val small = scratch.get(200)
        assertSame(large, small)
        small.fill(0, 0, 200)
        small[50] = -1
        val crop = SubtitleCrop.measure(strip, small)
        assertTrue(crop.dark)
        assertEquals(Box(36, 20, 49, 2), crop.source)
        scratch.clear()
        assertEquals(200, scratch.get(200).size)
    }

    @Test fun paddedAndNonStandardStridePackOnlyCropAndReuseStorage() {
        for (pixel in listOf(4, 6)) {
            val row = 5 * pixel + 8
            val plane = Plane(5, 4, row, pixel)
            val source = ByteBuffer.allocateDirect(7 + row * 3 + 4 * pixel + 4)
            source.position(7)
            for (y in 0..3) for (x in 0..4) source.putInt(7 + y * row + x * pixel, 10 * y + x)
            plane.copy(source)
            assertEquals(7, source.position())
            val packed = plane.packed(Box(1, 1, 3, 3))
            assertTrue(packed.isDirect)
            assertEquals(36, packed.capacity())
            assertEquals(listOf(11, 12, 13, 21, 22, 23, 31, 32, 33), List(9) { packed.int })
            val smaller = plane.packed(Box(3, 2, 2, 2))
            assertSame(packed, smaller)
            assertEquals(16, smaller.remaining())
            assertEquals(listOf(23, 24, 33, 34), List(4) { smaller.int })
            val full = plane.packed(null)
            assertEquals(80, full.remaining())
            assertSame(full, plane.packed(null))
            assertEquals(0, plane.bytes.position())
        }
    }

    @Test fun contiguousRegionsShareStorageAndDoNotMoveNativeCursor() {
        val plane = Plane(4, 3, 16, 4)
        val stripe = plane.packed(Box(0, 1, 4, 2))
        plane.bytes.putInt(16, 1234)
        assertEquals(32, stripe.remaining())
        assertEquals(1234, stripe.int)
        assertEquals(0, plane.bytes.position())
        assertSame(stripe, plane.packed(null))
        assertEquals(48, stripe.remaining())
    }

    @Test fun retainedRetryRewindsAndMaskOrFreshCopyInvalidatesPackedPixels() {
        val plane = Plane(4, 3, 20, 4)
        val crop = Box(1, 1, 2, 2)
        val source = ByteBuffer.wrap(ByteArray(60) { 1 })
        plane.copy(source)
        val first = plane.packed(crop)
        assertEquals(0x01010101, first.int)
        assertSame(first, plane.packed(crop))
        assertEquals(16, first.remaining())
        plane.mask(Box(1, 1, 1, 1))
        assertEquals(0, plane.packed(crop).int)
        source.array().fill(2)
        plane.copy(source)
        assertEquals(0x02020202, plane.packed(crop).int)
    }

    @Test fun perimeterSortIgnoresOldPatchAndClippedSamples() {
        val scratch = PixelScratch()
        val previous = scratch.get(512)
        previous.fill(-1)
        val expected = 0xff14385c.toInt()
        val actual = perimeterColor(Box(0, 0, 20, 10), 24, 12, scratch) { _, _ -> expected }
        assertEquals(expected, actual)
        assertSame(previous, scratch.get(216))
    }

    @Test fun fixedMaskSkipsOnlyExcludedSpanAndMovingPillIsRestored() {
        val retained = RetainedPlane()
        val excluded = Box(1, 1, 3, 2)
        val source = ByteBuffer.wrap(ByteArray(3 + 36 * 3 + 28) { 1 })
        source.position(3)
        val plane = retained.copy(5, 4, 36, 6, source, excluded)
        plane.maskHybrid(excluded, Box(0, 0, 1, 1), 5, 4)
        source.array().fill(2)
        assertSame(plane, retained.copy(5, 4, 36, 6, source, excluded))
        plane.maskHybrid(excluded, Box(4, 3, 1, 1), 5, 4)
        for (y in 0..3) for (x in 0..4) {
            val masked = y in 1..2 && x in 1..3 || x == 4 && y == 3
            assertEquals(if (masked) 0 else 0x02020202, plane.bytes.getInt(y * 36 + x * 6))
        }
        assertEquals(3, source.position())
        assertEquals(source.capacity(), source.limit())
        val unmasked = retained.copy(5, 4, 36, 6, source)
        assertNotSame(plane, unmasked)
        assertEquals(0x02020202, unmasked.bytes.getInt(42))
    }
}
