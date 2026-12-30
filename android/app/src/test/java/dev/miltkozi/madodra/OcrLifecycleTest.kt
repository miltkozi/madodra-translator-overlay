package dev.miltkozi.madodra

import android.graphics.Bitmap
import org.junit.Assert.*
import org.junit.Test

class OcrLifecycleTest {
    private class RecordingEngine : OcrEngine {
        var closes = 0
        var pending: (() -> Unit)? = null
        override fun recognize(bitmap: Bitmap): List<Line> = error("unused")
        override fun whenIdle(action: () -> Unit) { pending = action }
        override fun close() { closes++ }
    }

    @Test fun failedOnnxStartupRollsBackAndSelectsMlKitOnce() {
        for (failure in listOf(UnsatisfiedLinkError(), ExceptionInInitializerError(), IllegalStateException())) {
            val events = mutableListOf<String>()
            val mlKit = RecordingEngine()
            val engine = FallbackOcrEngine(primary = {
                events += "start"
                OcrSessions(AutoCloseable { events += "options" }, {}) { file, _ ->
                    if (file == "rec.onnx") throw failure
                    AutoCloseable { events += file }
                }
                error("unexpected successful startup")
            }, fallback = {
                events += "mlkit"
                mlKit
            }, notifyFallback = { events += "toast" })
            assertTrue(events.isEmpty())
            repeat(3) { assertSame(mlKit, engine.engine()) }
            assertEquals(listOf("start", "det.onnx", "options", "mlkit", "toast"), events)
            var released = false
            engine.whenIdle { released = true }
            assertFalse(released)
            engine.close()
            engine.close()
            assertEquals(1, mlKit.closes)
            requireNotNull(mlKit.pending).invoke()
            assertTrue(released)
        }
    }

    @Test fun unusedEngineDrainsWithoutInitializingAndSuccessfulPrimaryNeverFallsBack() {
        var starts = 0
        val preferred = RecordingEngine()
        fun wrapper() = FallbackOcrEngine({ starts++; preferred }, { error("unexpected fallback") },
            { fail("unexpected notification") })
        wrapper().close()
        assertEquals(0, starts)
        wrapper().use { engine -> repeat(2) { assertSame(preferred, engine.engine()) } }
        assertEquals(1, starts)
        assertEquals(1, preferred.closes)
    }

    private fun assertTerminalFailure(primary: Throwable, fallback: Throwable) {
        val attempts = mutableListOf<String>()
        val engine = FallbackOcrEngine(
            primary = { attempts += "onnx"; throw primary },
            fallback = { attempts += "mlkit"; throw fallback },
            notifyFallback = { fail("ML Kit never started") }
        )
        engine.use {
            val failure = assertThrows(OcrInitException::class.java) { it.engine() }
            assertSame(fallback, failure.cause)
            repeat(3) {
                assertSame(failure, assertThrows(OcrInitException::class.java) { engine.engine() })
            }
            assertEquals(listOf("onnx", "mlkit"), attempts)
            var released = false
            engine.whenIdle { released = true }
            assertTrue(released)
        }
    }

    @Test fun doubleExceptionCachesTerminalFailure() {
        assertTerminalFailure(IllegalArgumentException("dictionary"), IllegalStateException("ML Kit"))
    }

    @Test fun doubleLinkageErrorCachesTerminalFailure() {
        assertTerminalFailure(UnsatisfiedLinkError("ORT"), ExceptionInInitializerError("ML Kit"))
    }

    @Test fun fatalFallbackVmErrorPropagatesUnwrapped() {
        val failure = OutOfMemoryError("synthetic")
        FallbackOcrEngine({ throw UnsatisfiedLinkError() }, { throw failure }, { fail() }).use { engine ->
            assertSame(failure, assertThrows(OutOfMemoryError::class.java) { engine.engine() })
        }
    }

    @Test fun fatalVmErrorsAreNotConvertedToFallback() {
        val failure = OutOfMemoryError("synthetic")
        val engine = FallbackOcrEngine({ throw failure }, { error("unexpected fallback") }, { fail() })
        assertSame(failure, assertThrows(OutOfMemoryError::class.java) { engine.engine() })
        engine.close()
    }

    @Test fun optionsOutliveBothSessionsEvenIfClosingSessionsFails() {
        val closed = mutableListOf<String>()
        val options = AutoCloseable { closed += "options" }
        val sessions = OcrSessions(options, {}) { name, owner ->
            assertSame(options, owner)
            AutoCloseable {
                closed += name
                if (name == "rec.onnx") throw IllegalStateException()
                throw UnsatisfiedLinkError()
            }
        }
        assertTrue(closed.isEmpty())
        sessions.close()
        assertEquals(listOf("rec.onnx", "det.onnx", "options"), closed)
    }

    @Test fun failedConfigurationOrDetectorReleasesOnlyOptions() {
        for (configureFails in listOf(true, false)) {
            var closes = 0
            val failure = IllegalStateException()
            assertSame(failure, assertThrows(IllegalStateException::class.java) {
                OcrSessions<AutoCloseable, AutoCloseable>(AutoCloseable { closes++ }, {
                    if (configureFails) throw failure
                }) { name, _ ->
                    assertFalse(configureFails)
                    assertEquals("det.onnx", name)
                    throw failure
                }
            })
            assertEquals(1, closes)
        }
    }
}
