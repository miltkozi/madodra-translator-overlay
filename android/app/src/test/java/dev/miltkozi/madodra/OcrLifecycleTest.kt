package dev.miltkozi.madodra

import android.graphics.Bitmap
import ai.onnxruntime.OrtException
import ai.onnxruntime.OrtSession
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
                OcrSessions({ AutoCloseable { events += "options" } }, { _, _ -> }) { file, _ ->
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
            assertEquals(listOf("start", "options", "det.onnx", "options", "mlkit", "toast"), events)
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

    @Test fun separateOptionsOutliveTheirSessionsEvenIfClosingSessionsFails() {
        val closed = mutableListOf<String>()
        val options = mutableListOf<AutoCloseable>()
        val sessions = OcrSessions({
            val id = options.size
            AutoCloseable { closed += "options$id" }.also(options::add)
        }, { _, detector -> assertEquals(options.size == 1, detector) }) { name, owner ->
            assertSame(options.last(), owner)
            AutoCloseable {
                closed += name
                if (name == "rec.onnx") throw IllegalStateException()
                throw UnsatisfiedLinkError()
            }
        }
        assertTrue(closed.isEmpty())
        assertNotSame(options[0], options[1])
        assertSame(sessions.dynamicDetector, sessions.dynamicDetector)
        sessions.close()
        sessions.close()
        assertEquals(listOf("det.onnx", "options2", "rec.onnx", "options1", "det.onnx", "options0"), closed)
    }

    @Test fun failedConfigurationOrDetectorReleasesOnlyOptions() {
        for (configureFails in listOf(true, false)) {
            var closes = 0
            val failure = IllegalStateException()
            assertSame(failure, assertThrows(IllegalStateException::class.java) {
                OcrSessions<AutoCloseable, AutoCloseable>({ AutoCloseable { closes++ } }, { _, _ ->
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

    @Test fun failedAcceleratorRollsBackBeforeCleanCpuAndOneNotification() {
        for (failure in listOf(UnsatisfiedLinkError(), ai.onnxruntime.OrtException("QNN"), IllegalStateException())) {
            for (stage in listOf("configure", "det.onnx", "rec.onnx", "warmup")) {
                val events = mutableListOf<String>()
                fun sessions(label: String) = OcrSessions({
                    AutoCloseable { events += "$label options" }
                }, { _, _ ->
                    if (label == "qnn" && stage == "configure") throw failure
                }) { file, _ ->
                    if (label == "qnn" && file == stage) throw failure
                    AutoCloseable { events += "$label $file" }
                }
                validatedSessions({ sessions("qnn") }, { throw failure }, {
                    events += "cpu start"
                    sessions("cpu")
                }, { events += "toast" }).close()
                val rollback = when (stage) {
                    "configure", "det.onnx" -> listOf("qnn options")
                    "rec.onnx" -> listOf("qnn options", "qnn det.onnx", "qnn options")
                    else -> listOf("qnn rec.onnx", "qnn options", "qnn det.onnx", "qnn options")
                }
                assertEquals(stage, rollback + listOf("cpu start", "toast", "cpu rec.onnx", "cpu options",
                    "cpu det.onnx", "cpu options"), events)
            }
        }
    }

    @Test fun successfulWarmupKeepsSessionsAndFatalErrorDoesNotSelectCpu() {
        val session = RecordingEngine()
        fun select(warmup: (RecordingEngine) -> Unit) =
            validatedSessions({ session }, warmup, { error("unexpected CPU") }, { fail() })
        assertSame(session, select {})
        assertEquals(0, session.closes)
        assertThrows(OutOfMemoryError::class.java) { select { throw OutOfMemoryError("test") } }
        assertEquals(1, session.closes)
    }

    @Test fun dynamicInitOrInferenceFailureAfterWarmupReplacesPairOnceAtOriginalSize() {
        for (cause in listOf(UnsatisfiedLinkError(), OrtException("dynamic"))) {
            for (failOpening in listOf(true, false)) {
                var opens = 0
                var closes = 0
                var cpuStarts = 0
                var toasts = 0
                val accelerated = validatedSessions({
                    OcrSessions({ AutoCloseable {} }, { _, _ -> }) { _, _ ->
                        if (++opens == 3 && failOpening) throw cause
                        AutoCloseable { closes++ }
                    }
                }, { assertNotNull(it.detector) }, { error("warmup fallback") }, { fail() })
                val cpuDetector = AutoCloseable {}
                val cpuRecognizer = AutoCloseable {}
                DetectorSessions(accelerated, OcrAccelerator.NPU, {
                    assertEquals(if (failOpening) 2 else 3, closes)
                    cpuStarts++
                    OcrSessions({ AutoCloseable {} }, { _, _ -> }) { file, _ ->
                        if (file == "det.onnx") cpuDetector else cpuRecognizer
                    }
                }, { toasts++ }).use { sessions ->
                    sessions.detect(960, 448) { detector, _, _ ->
                        assertSame(accelerated.detector, detector)
                        floatArrayOf()
                    }
                    for ((w, h) in listOf(448 to 960, 448 to 960, 640 to 192, 960 to 448)) {
                        sessions.detect(w, h) { detector, width, height ->
                            assertEquals(w to h, width to height)
                            if (detector !== cpuDetector) throw cause
                            floatArrayOf()
                        }
                        assertSame(cpuRecognizer, sessions.recognizer)
                        assertEquals(OcrAccelerator.CPU, sessions.resolved)
                    }
                }
                assertEquals(3, opens)
                assertEquals(1, cpuStarts)
                assertEquals(1, toasts)
            }
        }
    }

    @Test fun failedCpuRecoveryIsTerminalEvenForLinkageErrors() {
        for (failOpening in listOf(true, false)) {
            var starts = 0
            fun pair() = OcrSessions({ AutoCloseable {} }, { _, _ -> }) { _, _ -> AutoCloseable {} }
            val failure = UnsatisfiedLinkError()
            DetectorSessions(pair(), OcrAccelerator.GPU, {
                starts++
                if (failOpening) throw failure
                pair()
            }, {}).use { sessions ->
                repeat(3) {
                    val terminal = assertThrows(OcrInitException::class.java) {
                        sessions.detect(640, 192) { _, _, _ -> throw failure }
                    }
                    assertSame(failure, terminal.cause)
                }
                assertEquals(1, starts)
            }
        }
    }

    @Test fun repeatedOrtExceptionOnCpuRetryCachesTerminalFailure() {
        var inferences = 0
        var notifications = 0
        var closes = 0
        fun pair() = OcrSessions({ AutoCloseable {} }, { _, _ -> }) { _, _ -> AutoCloseable { closes++ } }
        val retryFailure = OrtException("CPU retry")
        DetectorSessions(pair(), OcrAccelerator.NPU, ::pair, { notifications++ }).use { sessions ->
            fun attempt() = assertThrows(OcrInitException::class.java) {
                sessions.detect(448, 960) { _, _, _ ->
                    if (++inferences == 1) throw OrtException("portrait")
                    throw retryFailure
                }
            }
            val terminal = attempt()
            assertSame(retryFailure, terminal.cause)
            repeat(3) { assertSame(terminal, attempt()) }
            assertEquals(2, inferences)
            assertEquals(1, notifications)
            assertEquals(5, closes) // fixed, recognizer, dynamic, then the clean CPU pair
        }
    }

    @Test fun xnnpackDisablesOrtSpinningWithoutReducingCpuThreads() {
        for (xnnpack in listOf(true, false)) {
            OrtSession.SessionOptions().use { options ->
                assertEquals(minOf(4, Runtime.getRuntime().availableProcessors()), configureCpuThreads(options, xnnpack))
                assertEquals(if (xnnpack) "0" else null, options.configEntries["session.intra_op.allow_spinning"])
            }
        }
    }
}
