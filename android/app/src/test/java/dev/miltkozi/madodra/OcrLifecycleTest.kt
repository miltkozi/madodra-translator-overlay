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
        }, { _, tier -> assertEquals(options.size == 1, tier.qnn) },
            detectorTiers = OcrTier.accelerated) { name, owner ->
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

    @Test fun failedNotificationClosesValidatedCpuReplacementAndRethrows() {
        val accelerated = RecordingEngine()
        val replacement = RecordingEngine()
        val cause = OrtException("warmup")
        val notification = IllegalStateException("notification")
        val thrown = assertThrows(IllegalStateException::class.java) {
            validatedSessions({ accelerated }, { throw cause }, { replacement }, {
                assertSame(cause, it)
                throw notification
            })
        }
        assertSame(notification, thrown)
        assertEquals(1, accelerated.closes)
        assertEquals(1, replacement.closes)
    }

    @Test fun failedCpuInitStillPreservesOriginalWarmupDiagnostic() {
        val stats = OcrStats()
        val cause = IllegalStateException("no_qnn_nodes")
        val cpuFailure = UnsatisfiedLinkError()
        val failure = assertThrows(UnsatisfiedLinkError::class.java) {
            validatedSessions({ RecordingEngine() }, { throw cause }, cpu = {
                assertEquals("warmup: no_qnn_nodes", stats.fallbackReason)
                throw cpuFailure
            }, notifyFallback = { fail("CPU never started") }, recordFailure = {
                assertSame(cause, it)
                stats.acceleratorFallbackLog(OcrAccelerator.NPU, "warmup", it)
            })
        }
        assertSame(cpuFailure, failure)
        assertTrue(stats.diagnostic().contains("warmup: no_qnn_nodes"))
    }

    @Test fun runtimeNotificationFailureClosesBothPairsOnceAndStopsFurtherReads() {
        val closed = mutableListOf<String>()
        fun pair(label: String) = OcrSessions({ AutoCloseable { closed += "$label opt" } },
            { _, _ -> }) { file, _ -> AutoCloseable { closed += "$label $file" } }
        val cause = OrtException("QNN")
        val notification = IllegalStateException("notification")
        DetectorSessions(pair("qnn"), OcrAccelerator.GPU, { pair("cpu") }, {
            assertSame(cause, it)
            throw notification
        }).use { sessions ->
            val terminal = assertThrows(OcrInitException::class.java) {
                sessions.detect(960, 448) { _, _, _ -> throw cause }
            }
            assertSame(notification, terminal.cause)
            assertEquals(8, closed.size)
            assertSame(terminal, assertThrows(OcrInitException::class.java) {
                sessions.detect(960, 448) { _, _, _ -> error("must not use closed sessions") }
            })
        }
        assertEquals(listOf("qnn rec.onnx", "qnn opt", "qnn det.onnx", "qnn opt",
            "cpu rec.onnx", "cpu opt", "cpu det.onnx", "cpu opt"), closed)
    }

    @Test fun warmedRuntimeFailureRecordsCauseBeforeCpuAndNotifiesOnce() {
        val stats = OcrStats()
        val cause = IllegalStateException("QNN input shape /private/Conv")
        val events = mutableListOf<String>()
        fun pair() = OcrSessions({ AutoCloseable {} }, { _, _ -> }) { _, _ -> RecordingEngine() }
        val warmed = validatedSessions(::pair, { events += "warmup" }, { error("unexpected") }, { fail() })
        DetectorSessions(warmed, OcrAccelerator.NPU, { events += "cpu"; pair() }, {
            assertSame(cause, it)
            events += "notify"
        }, recordFailure = {
            events += stats.acceleratorFallbackLog(OcrAccelerator.NPU, "runtime", it)
        }).use { sessions ->
            repeat(2) {
                sessions.detect(960, 448) { detector, _, _ ->
                    if (detector === warmed.detector) throw cause
                    floatArrayOf()
                }
            }
        }
        assertEquals(listOf("warmup", "ocr accel fallback requested=npu stage=runtime error=IllegalStateException: QNN input shape",
            "cpu", "notify"), events)
        assertEquals("runtime: QNN input shape", stats.fallbackReason)
    }

    private val nonfiniteScores = listOf(Float.NaN, Float.POSITIVE_INFINITY, Float.NEGATIVE_INFINITY)

    private fun detectorPair() =
        OcrSessions({ AutoCloseable {} }, { _, _ -> }) { _, _ -> RecordingEngine() }

    @Test fun nonfiniteQnnFrameClosesWarmedPairAndRetriesOnCpuOnce() {
        for (requested in listOf(OcrAccelerator.NPU, OcrAccelerator.GPU)) {
            for (invalid in nonfiniteScores) {
                val stats = OcrStats()
                val events = mutableListOf<String>()
                val warmed = validatedSessions(::detectorPair, { events += "warmup" }, { error("unexpected") }, { fail() })
                val cpu = detectorPair()
                DetectorSessions(warmed, requested, {
                    assertEquals(1, warmed.detector.closes)
                    assertEquals(1, warmed.recognizer.closes)
                    events += "cpu"
                    cpu
                }, { events += "notify" }, recordFailure = {
                    events += stats.acceleratorFallbackLog(requested, "runtime", it)
                }).use { sessions ->
                    val scores = FloatArray(QNN_WIDTH * QNN_HEIGHT + 1)
                    scores[scores.lastIndex] = Float.NaN // Unused recognizer tail.
                    assertSame(scores, sessions.detect(QNN_WIDTH, QNN_HEIGHT) { _, _, _ -> scores })
                    assertEquals(requested, sessions.resolved)
                    scores[scores.lastIndex - 1] = invalid
                    repeat(2) {
                        val result = sessions.detect(QNN_WIDTH, QNN_HEIGHT) { detector, width, height ->
                            assertEquals(QNN_WIDTH to QNN_HEIGHT, width to height)
                            if (detector === warmed.detector) {
                                events += "qnn frame"
                                scores
                            } else {
                                assertSame(cpu.detector, detector)
                                events += "cpu frame"
                                floatArrayOf(.75f)
                            }
                        }
                        assertArrayEquals(floatArrayOf(.75f), result, 0f)
                        assertEquals(OcrAccelerator.CPU, sessions.resolved)
                        assertSame(cpu.recognizer, sessions.recognizer)
                    }
                }
                assertEquals("runtime: nonfinite_output", stats.fallbackReason)
                assertEquals(listOf("warmup", "qnn frame",
                    "ocr accel fallback requested=${requested.key} stage=runtime error=IllegalStateException: nonfinite_output",
                    "cpu", "notify", "cpu frame", "cpu frame"), events)
                assertEquals(1, warmed.detector.closes)
                assertEquals(1, warmed.recognizer.closes)
                assertEquals(1, cpu.detector.closes)
                assertEquals(1, cpu.recognizer.closes)
            }
        }
    }

    @Test fun cpuRejectsNonfiniteScoresAndPropagatesInferenceErrors() {
        val cpu = detectorPair()
        DetectorSessions(cpu, OcrAccelerator.CPU, { error("unexpected CPU replacement") },
            { fail("unexpected notification") }, { fail("unexpected fallback") }).use { sessions ->
            for (invalid in nonfiniteScores) {
                val scores = floatArrayOf(invalid)
                assertEquals("nonfinite_output", assertThrows(IllegalStateException::class.java) {
                    sessions.detect(QNN_WIDTH, QNN_HEIGHT) { detector, _, _ ->
                        assertSame(cpu.detector, detector)
                        scores
                    }
                }.message)
                val failure = OrtException("CPU inference")
                assertSame(failure, assertThrows(OrtException::class.java) {
                    sessions.detect(QNN_WIDTH, QNN_HEIGHT) { _, _, _ -> throw failure }
                })
                assertEquals(OcrAccelerator.CPU, sessions.resolved)
                assertEquals(0, cpu.detector.closes)
            }
        }
        assertEquals(1, cpu.detector.closes)
    }

    @Test fun dynamicCpuNonfiniteScoresCoolOnlyTheirShapeAndKeepTheFixedQnnDetector() {
        for (requested in listOf(OcrAccelerator.NPU, OcrAccelerator.GPU)) {
            val pair = detectorPair()
            var now = 0L
            DetectorSessions(pair, requested, { error("unexpected CPU replacement") },
                { fail("unexpected notification") }, { fail("unexpected fallback") }, nowMs = { now }).use { sessions ->
                for (invalid in nonfiniteScores) {
                    val attempts = mutableListOf<RecordingEngine>()
                    fun detect() = sessions.detect(QNN_HEIGHT, QNN_WIDTH) { detector, _, _ ->
                        attempts += detector
                        floatArrayOf(.8f, invalid)
                    }
                    val failed = assertThrows(DynamicDetectorCooldown::class.java) { detect() }
                    assertEquals("nonfinite_output", failed.cause?.message)
                    assertEquals(2000L, failed.delayMs)
                    assertEquals(2, attempts.size)
                    assertNotSame(attempts.first(), attempts.last())
                    assertTrue(attempts.all { it.closes == 1 })
                    now += 1999
                    assertEquals(1L, assertThrows(DynamicDetectorCooldown::class.java) { detect() }.delayMs)
                    assertEquals(2, attempts.size)
                    assertEquals(requested, sessions.resolved)
                    sessions.detect(QNN_WIDTH, QNN_HEIGHT) { detector, _, _ ->
                        assertSame(pair.detector, detector)
                        floatArrayOf(.75f)
                    }
                    sessions.detect(320, 192) { _, _, _ -> floatArrayOf(.9f) }
                    now++
                    sessions.detect(QNN_HEIGHT, QNN_WIDTH) { _, _, _ -> floatArrayOf(.8f) }
                }
            }
            assertEquals(1, pair.dynamicDetector.closes)
            assertEquals(1, pair.detector.closes)
        }
    }

    @Test fun nonfiniteCpuRetryAndLaterFramesNeverRepeatQnnFallback() {
        for (invalid in nonfiniteScores) {
            val qnn = detectorPair()
            val cpu = detectorPair()
            val events = mutableListOf<String>()
            DetectorSessions(qnn, OcrAccelerator.NPU, { events += "open"; cpu },
                { events += "notify" }, { events += it.message.orEmpty() }).use { sessions ->
                val scores = floatArrayOf(invalid)
                repeat(2) {
                    assertEquals("nonfinite_output", assertThrows(IllegalStateException::class.java) {
                        sessions.detect(QNN_WIDTH, QNN_HEIGHT) { detector, _, _ ->
                            if (detector === qnn.detector) events += "qnn"
                            else {
                                assertSame(cpu.detector, detector)
                                events += "cpu"
                            }
                            scores
                        }
                    }.message)
                    assertEquals(OcrAccelerator.CPU, sessions.resolved)
                }
                val failure = OrtException("later CPU frame")
                assertSame(failure, assertThrows(OrtException::class.java) {
                    sessions.detect(QNN_WIDTH, QNN_HEIGHT) { _, _, _ -> throw failure }
                })
            }
            assertEquals(listOf("qnn", "nonfinite_output", "open", "notify", "cpu", "cpu"), events)
            assertEquals(1, qnn.detector.closes)
            assertEquals(1, cpu.detector.closes)
        }
    }

    @Test fun cpuRetryExceptionAfterNonfiniteQnnIsTerminalAndPreservesCause() {
        for (invalid in nonfiniteScores) {
            val qnn = detectorPair()
            val cpu = detectorPair()
            val failure = OrtException("CPU retry")
            var starts = 0
            var notifications = 0
            DetectorSessions(qnn, OcrAccelerator.GPU, { starts++; cpu }, { notifications++ }).use { sessions ->
                val terminal = assertThrows(OcrInitException::class.java) {
                    sessions.detect(QNN_WIDTH, QNN_HEIGHT) { detector, _, _ ->
                        if (detector === qnn.detector) floatArrayOf(invalid) else {
                            assertSame(cpu.detector, detector)
                            throw failure
                        }
                    }
                }
                assertSame(failure, terminal.cause)
                assertSame(terminal, assertThrows(OcrInitException::class.java) {
                    sessions.detect(QNN_WIDTH, QNN_HEIGHT) { _, _, _ -> error("closed detector reused") }
                })
            }
            assertEquals(1, starts)
            assertEquals(1, notifications)
            assertEquals(1, qnn.detector.closes)
            assertEquals(1, cpu.detector.closes)
        }
    }

    @Test fun reopeningStatsClearsPreviousMembershipTimingsAndFallback() {
        val stats = OcrStats()
        stats.beginOpen(OcrChoice.ONNX_V6_SMALL, OcrAccelerator.NPU)
        stats.resolved = OcrAccelerator.NPU
        stats.initMs = 25
        stats.detection(OcrAccelerator.NPU, 9_000_000L)
        stats.detection(OcrAccelerator.CPU, 3_000_000L)
        stats.recNs = 5_000_000L
        stats.fallbackReason = "runtime: QNN"
        assertTrue(stats.diagnostic().contains("initMs=25 detMs=12 recMs=5"))
        stats.beginOpen(OcrChoice.ONNX_HYBRID_5S, OcrAccelerator.GPU)
        assertEquals("model=onnx_5s requested=gpu resolved=cpu\ninitMs=0 detMs=0 recMs=0", stats.diagnostic())
        stats.detection(OcrAccelerator.GPU, 1_000_000L)
        assertTrue(stats.diagnostic().contains("resolved=gpu_qnn\n"))
    }

    @Test fun replacingAndClosingProfileDirectoryDeletesPartialFiles() {
        val cache = java.nio.file.Files.createTempDirectory("ocr-cache").toFile()
        try {
            QnnDetector(null, OcrAccelerator.NPU).use { qnn ->
                val first = qnn.replaceProfileDir(cache)
                first.resolve("warmup_123.json").writeText("[{")
                val second = qnn.replaceProfileDir(cache)
                assertNotEquals(first, second)
                assertFalse(first.exists())
                assertTrue(second.isDirectory)
                second.resolve("warmup_123.json").writeText("[{")
            }
            assertTrue(cache.listFiles()!!.isEmpty())
        } finally { cache.deleteRecursively() }
    }

    @Test fun dynamicInitOrInferenceFailurePreservesFixedDetector() {
        for (cause in listOf(UnsatisfiedLinkError(), OrtException("dynamic"))) {
            for (failOpening in listOf(true, false)) {
                var opens = 0
                var closes = 0
                val pair = OcrSessions({ AutoCloseable {} }, { _, _ -> }) { _, _ ->
                    if (++opens == 3 && failOpening) throw cause
                    AutoCloseable { closes++ }
                }
                DetectorSessions(pair, OcrAccelerator.NPU, { error("unexpected CPU fallback") }, { fail() }).use { sessions ->
                    var calls = 0
                    val result = sessions.detect(448, 960) { _, _, _ ->
                        if (++calls == 1 && !failOpening) throw cause
                        floatArrayOf(.9f)
                    }
                    assertEquals(.9f, result.single())
                    assertEquals(4, opens)
                    assertEquals(if (failOpening) 0 else 1, closes)
                    sessions.detect(960, 448) { detector, _, _ ->
                        assertSame(pair.detector, detector)
                        floatArrayOf()
                    }
                    assertSame(pair.recognizer, sessions.recognizer)
                    assertEquals(OcrAccelerator.NPU, sessions.resolved)
                }
                assertEquals(if (failOpening) 3 else 4, closes)
            }
        }
    }

    @Test fun dynamicFailureHasOneRetryAndNeverRetiresFixedSessions() {
        val pair = detectorPair()
        var runs = 0
        DetectorSessions(pair, OcrAccelerator.NPU, { error("unexpected fallback") }, { fail() }).use { sessions ->
            repeat(4) {
                assertThrows(IllegalStateException::class.java) {
                    sessions.detect(320, 192) { _, _, _ -> ++runs; throw OrtException("dynamic") }
                }
            }
            assertEquals(2, runs)
            assertSame(pair.recognizer, sessions.recognizer)
            sessions.detect(QNN_WIDTH, QNN_HEIGHT) { detector, _, _ ->
                assertSame(pair.detector, detector)
                floatArrayOf(.8f)
            }
        }
    }

    @Test fun dynamicCooldownIsPerShapeAndResetsAfterAHealthyRead() {
        var now = 0L
        val pair = detectorPair()
        var runs = 0
        DetectorSessions(pair, OcrAccelerator.NPU, { error("unexpected fallback") }, { fail() },
            nowMs = { now }).use { sessions ->
            fun failure() = assertThrows(DynamicDetectorCooldown::class.java) {
                sessions.detect(960, 544) { _, _, _ -> runs++; throw OrtException("dynamic") }
            }
            assertEquals(2000L, failure().delayMs)
            now = 1999
            assertEquals(1L, failure().delayMs)
            assertEquals(2, runs)
            for ((w, h) in listOf(320 to 192, 960 to 96, QNN_WIDTH to QNN_HEIGHT)) {
                assertEquals(.95f, sessions.detect(w, h) { _, _, _ -> floatArrayOf(.95f) }.single())
            }
            now = 2000
            assertEquals(4000L, failure().delayMs)
            assertEquals(4, runs)
            now = 6000
            assertEquals(.8f, sessions.detect(960, 544) { _, _, _ -> floatArrayOf(.8f) }.single())
            assertEquals(2000L, failure().delayMs)
            assertEquals(6, runs)
            assertSame(pair.recognizer, sessions.recognizer)
            assertEquals(OcrAccelerator.NPU, sessions.resolved)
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
                        sessions.detect(960, 448) { _, _, _ -> throw failure }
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
                sessions.detect(960, 448) { _, _, _ ->
                    if (++inferences == 1) throw OrtException("portrait")
                    throw retryFailure
                }
            }
            val terminal = attempt()
            assertSame(retryFailure, terminal.cause)
            repeat(3) { assertSame(terminal, attempt()) }
            assertEquals(2, inferences)
            assertEquals(1, notifications)
            assertEquals(4, closes) // fixed, recognizer, then the clean CPU pair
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

    @Test fun cpuRecognizerAndDynamicDetectorRetryIndependentlyOfWarmedQnn() {
        val attempts = mutableListOf<OcrTier>()
        val closed = mutableListOf<String>()
        val failures = mutableListOf<String>()
        var warmups = 0
        val selected = validatedSessions({
            OcrSessions({
                val id = attempts.size
                AutoCloseable { closed += "opt$id" }
            }, { _, tier ->
                attempts += tier
                if (tier == OcrTier.XNNPACK_BASIC) throw UnsatisfiedLinkError()
            }, cpuTiers = OcrTier.cpu(true), detectorTiers = OcrTier.accelerated,
                onFailure = { stage, tier, _ -> failures += "$stage $tier" }) { file, _ ->
                val tier = attempts.last()
                if (tier == OcrTier.XNNPACK_ALL)
                    throw OrtException(OrtException.OrtErrorCode.ORT_NOT_IMPLEMENTED, "FusedConv")
                AutoCloseable { closed += "$file $tier" }
            }
        }, { warmups++ }, { error("must keep QNN detector") }, { fail("unexpected fallback") })
        selected.use {
            assertEquals(1, warmups)
            assertEquals(listOf("opt1", "opt2"), closed)
            assertSame(it.dynamicDetector, it.dynamicDetector)
            assertEquals(listOf("opt1", "opt2", "opt4", "opt5"), closed)
            assertEquals(listOf(OcrTier.QNN_ALL, OcrTier.XNNPACK_ALL, OcrTier.XNNPACK_BASIC, OcrTier.CPU_BASIC,
                OcrTier.XNNPACK_ALL, OcrTier.XNNPACK_BASIC, OcrTier.CPU_BASIC), attempts)
            assertEquals(listOf("init_rec XNNPACK_ALL", "init_rec XNNPACK_BASIC",
                "init_det XNNPACK_ALL", "init_det XNNPACK_BASIC"), failures)
        }
        assertEquals(listOf("det.onnx CPU_BASIC", "opt6", "rec.onnx CPU_BASIC", "opt3",
            "det.onnx QNN_ALL", "opt0"), closed.takeLast(6))
    }

    @Test fun qnnAllFailureRetriesQnnBasicWithFreshOptionsBeforeWarmup() {
        val events = mutableListOf<String>()
        var next = 0
        val selected = validatedSessions({
            OcrSessions({
                val id = ++next
                AutoCloseable { events += "close$id" }
            }, { _, tier -> events += tier.name }, cpuTiers = OcrTier.cpu(false),
                detectorTiers = OcrTier.accelerated,
                onFailure = { stage, _, _ -> events += stage }) { file, _ ->
                if (next == 1) throw OrtException(OrtException.OrtErrorCode.ORT_NOT_IMPLEMENTED, "Conv")
                AutoCloseable { events += file }
            }
        }, { events += "warmup" }, { error("unexpected CPU") }, { fail() })
        selected.close()
        assertEquals(listOf("QNN_ALL", "close1", "init_det", "QNN_BASIC", "CPU_ALL", "warmup",
            "rec.onnx", "close3", "det.onnx", "close2"), events)
    }

    @Test fun plainCpuSkipsUnavailableXnnpackAndRetriesEachModelSeparately() {
        val attempts = mutableListOf<OcrTier>()
        OcrSessions({ AutoCloseable {} }, { _, tier -> attempts += tier },
            cpuTiers = OcrTier.cpu(false)) { _, _ ->
            if (attempts.last().optimized) throw OrtException("unsupported fusion")
            AutoCloseable {}
        }.close()
        assertEquals(listOf(OcrTier.CPU_ALL, OcrTier.CPU_BASIC, OcrTier.CPU_ALL, OcrTier.CPU_BASIC), attempts)
    }

    @Test fun thirdFailedCycleFallsBackOnlyForTheAffectedSizeAndAnnouncesOnce() {
        var now = 0L
        var attempts = 0
        val pair = detectorPair()
        DetectorSessions(pair, OcrAccelerator.NPU, { error("unexpected replacement") }, { fail() },
            nowMs = { now }).use { sessions ->
            fun detect() = sessions.detect(960, 544) { _, _, _ -> attempts++; throw OrtException("dynamic") }
            repeat(2) {
                now += assertThrows(DynamicDetectorCooldown::class.java) { detect() }.delayMs
            }
            assertTrue(assertThrows(DynamicDetectorFallback::class.java) { detect() }.first)
            now += 60000
            assertFalse(assertThrows(DynamicDetectorFallback::class.java) { detect() }.first)
            assertEquals(6, attempts)
            sessions.detect(320, 192) { _, _, _ -> floatArrayOf(.8f) }
            sessions.detect(QNN_WIDTH, QNN_HEIGHT) { detector, _, _ ->
                assertSame(pair.detector, detector)
                floatArrayOf(.9f)
            }
            assertEquals(OcrAccelerator.NPU, sessions.resolved)
        }
    }

    @Test fun switchedShapeSurvivesTemporaryFailureQueueEviction() {
        var now = 0L
        val pair = detectorPair()
        DetectorSessions(pair, OcrAccelerator.NPU, { error("unexpected replacement") }, { fail() },
            nowMs = { now }).use { sessions ->
            fun broken(w: Int, h: Int) = sessions.detect(w, h) { _, _, _ -> throw OrtException("dynamic") }
            repeat(2) {
                now += assertThrows(DynamicDetectorCooldown::class.java) { broken(960, 544) }.delayMs
            }
            assertTrue(assertThrows(DynamicDetectorFallback::class.java) { broken(960, 544) }.first)
            repeat(40) {
                assertThrows(DynamicDetectorCooldown::class.java) { broken(32 * (it % 20 + 1), 96 + 32 * (it / 20)) }
            }
            now += 60000
            val fallback = assertThrows(DynamicDetectorFallback::class.java) {
                sessions.detect(960, 544) { _, _, _ -> error("switched detector invoked again") }
            }
            assertFalse(fallback.first)
        }
    }

    @Test fun switchedShapeStaysOnMlKitAfterFixedQnnFailureReplacesThePair() {
        var now = 0L
        val qnn = detectorPair()
        val cpu = detectorPair()
        DetectorSessions(qnn, OcrAccelerator.NPU, { cpu }, {}, nowMs = { now }).use { sessions ->
            fun broken() = sessions.detect(960, 544) { _, _, _ -> throw OrtException("dynamic") }
            repeat(2) {
                now += assertThrows(DynamicDetectorCooldown::class.java) { broken() }.delayMs
            }
            assertTrue(assertThrows(DynamicDetectorFallback::class.java) { broken() }.first)
            sessions.detect(QNN_WIDTH, QNN_HEIGHT) { detector, _, _ ->
                if (detector === qnn.detector) throw OrtException("fixed")
                assertSame(cpu.detector, detector)
                floatArrayOf(.9f)
            }
            assertEquals(OcrAccelerator.CPU, sessions.resolved)
            val fallback = assertThrows(DynamicDetectorFallback::class.java) {
                sessions.detect(960, 544) { _, _, _ -> error("switched shape ran on CPU") }
            }
            assertFalse(fallback.first)
            sessions.detect(320, 192) { detector, _, _ ->
                assertSame(cpu.detector, detector)
                floatArrayOf(.9f)
            }
        }
    }
}
