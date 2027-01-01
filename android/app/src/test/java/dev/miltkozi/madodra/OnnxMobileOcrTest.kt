package dev.miltkozi.madodra

import ai.onnxruntime.OnnxTensor
import ai.onnxruntime.OrtEnvironment
import ai.onnxruntime.OrtSession
import ai.onnxruntime.TensorInfo
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.FloatBuffer
import java.nio.channels.FileChannel
import java.nio.file.Files
import org.junit.Assert.*
import org.junit.Test

class OnnxMobileOcrTest {
    @Test fun strideAspectAndRecognitionBuckets() {
        assertEquals(960 to 448, detectorSize(1544, 720))
        assertEquals(448 to 960, detectorSize(720, 1544))
        assertEquals(640 to 192, detectorSize(640, 190))
        assertEquals(32 to 32, detectorSize(1, 1))
        assertThrows(IllegalArgumentException::class.java) { detectorSize(0, 10) }
        assertEquals(114 to 128, recognitionSize(Box(0, 0, 90, 30), 720))
        assertEquals(256 to 256, recognitionSize(Box(0, 0, 210, 30), 720))
        assertEquals(320 to 512, recognitionSize(Box(0, 500, 360, 30), 720))
        assertEquals(512 to 512, recognitionSize(Box(0, 0, 900, 30), 720))
    }

    @Test fun bilinearBgrNormalizationContrastAndZeroPadding() {
        val input = OcrInput()
        val pixels = intArrayOf(0, 0xff0000, 0xffffff, 0)
        val crop = Box(1, 0, 2, 1)
        val det = input.resize(pixels, 4, crop, 1, 1)
        assertEquals((.5f - .485f) / .229f, det[0], 1e-5f)
        assertEquals((.5f - .456f) / .224f, det[1], 1e-5f)
        assertEquals((1f - .406f) / .225f, det[2], 1e-5f)
        val rec = input.resize(pixels, 4, crop, 2, 1, 3, false)
        assertArrayEquals(floatArrayOf(-1f, 1f, 0f, -1f, 1f, 0f, 1f, 1f, 0f), rec, 1e-6f)
        val white = input.resize(pixels, 4, Box(2, 0, 1, 1), 1, 1, 3, false)
        assertEquals(.65f, white[0], 1e-6f)
        assertEquals(0f, white[1], 0f)
    }

    @Test fun detectorPreservesFaintAndWhiteStrokesOnLightGray() {
        val pixels = intArrayOf(0xc0c0c0, 0xd8d8d8, 0xffffff)
        val data = OcrInput().resize(pixels, 3, Box(0, 0, 3, 1), 3, 1)
        for (channel in 0..2) {
            val i = channel * 3
            assertTrue(data[i] < data[i + 1] && data[i + 1] < data[i + 2])
        }
    }

    @Test fun dbNetUnclipsScalesClampsAndFiltersByComponentMeanAndArea() {
        val db = DbNet()
        val map = FloatArray(60 * 30)
        fun fill(x: Int, y: Int, width: Int, height: Int, score: Float) {
            for (row in y until y + height) map.fill(score, row * 60 + x, row * 60 + x + width)
        }
        fill(42, 0, 18, 6, .9f)
        fill(5, 8, 12, 4, .61f)
        fill(30, 10, 3, 3, 1f)
        fill(0, 26, 12, 4, .8f)
        assertEquals(listOf(Box(76, 0, 44, 20), Box(0, 47, 29, 13)), db.boxes(map, 60, 30, 120, 60))
        assertTrue(db.boxes(FloatArray(16), 4, 4, 4, 4).isEmpty())
    }

    @Test fun dbNetDiagonalConnectivityFragmentJoiningAndRowOrder() {
        val map = FloatArray(80 * 40)
        for (y in 0..2) for (x in 0..2) {
            map[(y + 5) * 80 + x + 15] = .8f
            map[(y + 8) * 80 + x + 18] = .8f
        }
        // Extend the diagonal component horizontally so it passes the final aspect filter.
        for (x in 21..24) map[10 * 80 + x] = .8f
        for (y in 25..28) for (x in 0..19) {
            map[y * 80 + x] = .9f
            map[y * 80 + x + 28] = .9f
        }
        val boxes = DbNet().boxes(map, 80, 40, 80, 40)
        assertEquals(2, boxes.size)
        assertTrue(boxes[0].y < boxes[1].y)
        assertTrue(boxes[1].x == 0 && boxes[1].right >= 48)
    }

    @Test fun ctcCollapsesAdjacentTokensButCountsPostBlankRepeatsAndSpace() {
        val decoder = CtcDecoder(listOf("彼", "女"))
        val box = Box(10, 20, 300, 30)
        val scores = FloatArray(8 * 5)
        fun step(t: Int, token: Int, score: Float) { scores[t * 5 + token] = score }
        step(0, 1, .9f)
        step(1, 1, .99f)
        step(2, 0, 1f)
        step(3, 1, .7f)
        step(4, 3, .6f)
        step(5, 4, .99f) // unknown, never included in the mean
        step(6, 2, 1f)
        step(7, 0, .8f)
        val result = requireNotNull(decoder.decode(scores, 8, box, 5))
        assertEquals("彼彼 女", result.text)
        assertEquals(.8f, result.confidence, 1e-6f)
        assertEquals(result, Line(result.text, 10, 20, 300, 30, result.confidence))
        for (row in listOf(floatArrayOf(1f, 0f, 0f, 0f), floatArrayOf(0f, 0f, 0f, 1f),
            floatArrayOf(.2f, .4f, .3f, .1f))) assertNull(decoder.decode(row, 1, box))
    }

    @Test fun ctcReadsOnlyTheRequestedBatchSlot() {
        val decoder = CtcDecoder(listOf("は", "い"))
        val box = Box(100, 200, 48, 24)
        val scores = FloatArray(3 * decoder.classes)
        scores[1] = 1f
        scores[decoder.classes] = 1f
        scores[2 * decoder.classes + 2] = 1f
        assertEquals("は", decoder.decode(scores, 1, box)?.text)
        assertNull(decoder.decode(scores, 1, box, start = decoder.classes))
        assertEquals("い", decoder.decode(scores, 1, box, start = 2 * decoder.classes)?.text)
    }

    @Test fun enginePreferenceRoundTripsAndDefaultsForOldOrDamagedSettings() {
        val persisted = mutableMapOf<String, Any>()
        fun read() = PreferenceReader { persisted }
        assertEquals(OcrChoice.ONNX_V6_SMALL, read().ocrEngine)
        assertEquals(OcrChoice.ONNX_V6_SMALL, OcrChoice.entries.first())
        assertEquals("mlkit", OcrChoice.MLKIT.key)
        assertEquals("onnx_v6_small", OcrChoice.ONNX_V6_SMALL.key)
        assertEquals("onnx_5s", OcrChoice.ONNX_HYBRID_5S.key)
        assertEquals(OcrAccelerator.CPU, read().ocrAccelerator)
        assertEquals(listOf("cpu", "npu", "gpu"), OcrAccelerator.entries.map { it.key })
        for (choice in OcrChoice.entries) {
            persisted[OcrChoice.PREFERENCE] = choice.key
            for (backend in OcrAccelerator.entries) {
                persisted[OcrAccelerator.PREFERENCE] = backend.key
                assertEquals(choice, read().ocrEngine)
                assertEquals(backend, read().ocrAccelerator)
            }
        }
        persisted["ocr_accelerator"] = "unknown"
        assertEquals(OcrAccelerator.CPU, read().ocrAccelerator)
        persisted["ocr_accelerator"] = 42
        val damaged = read()
        assertEquals(OcrAccelerator.CPU, damaged.ocrAccelerator)
        assertTrue(damaged.damaged)
        persisted["ocr_engine"] = "unsupported"
        assertEquals(OcrChoice.ONNX_V6_SMALL, read().ocrEngine)
        persisted["ocr_engine"] = false
        val reader = read()
        assertEquals(OcrChoice.ONNX_V6_SMALL, reader.ocrEngine)
        assertTrue(reader.damaged)
    }

    private class Fixture(val argb: IntArray, val w: Int, val h: Int) {
        val size = captureSize(w, h)
        fun capture(): IntArray {
            val (cw, ch) = size
            return IntArray(cw * ch) { i -> argb[(i / cw * h / ch) * w + i % cw * w / cw] }
        }
    }

    private fun fixture(name: String): Fixture {
        val fixture = File(System.getProperty("madodra.qa", "../../qa"), name)
        org.junit.Assume.assumeTrue("Optional OCR fixture unavailable: $name", fixture.isFile)
        // The Android test compile classpath omits the host JDK's ImageIO.
        val image = Class.forName("javax.imageio.ImageIO").getMethod("read", File::class.java).invoke(null, fixture)
        val w = image.javaClass.getMethod("getWidth").invoke(image) as Int
        val h = image.javaClass.getMethod("getHeight").invoke(image) as Int
        val int = Integer.TYPE
        val argb = image.javaClass.getMethod("getRGB", int, int, int, int, IntArray::class.java, int, int)
            .invoke(image, 0, 0, w, h, null, 0, w) as IntArray
        return Fixture(argb, w, h)
    }

    // Android's unit-test compile classpath excludes java.desktop. Render the
    // antialiased overlays using the host JDK at runtime.
    private fun render(pixels: IntArray, w: Int, h: Int, text: String, x: Int, y: Int,
                       size: Int, rgb: Int, panelRadius: Int? = null): IntArray {
        val int = Integer.TYPE
        val imageClass = Class.forName("java.awt.image.BufferedImage")
        val image = imageClass.getConstructor(int, int, int).newInstance(w, h, 1)
        val signature = arrayOf(int, int, int, int, IntArray::class.java, int, int)
        imageClass.getMethod("setRGB", *signature).invoke(image, 0, 0, w, h, pixels, 0, w)
        val g = imageClass.getMethod("createGraphics").invoke(image)
        val graphics = Class.forName("java.awt.Graphics2D")
        val color = Class.forName("java.awt.Color")
        val font = Class.forName("java.awt.Font")
        val hints = Class.forName("java.awt.RenderingHints")
        fun paint(value: Int) {
            graphics.getMethod("setColor", color).invoke(g, color.getConstructor(int).newInstance(value))
        }
        try {
            val face = font.getConstructor(String::class.java, int, int).newInstance("Meiryo", 0, size)
            check(font.getMethod("canDisplayUpTo", String::class.java).invoke(face, text) == -1)
            graphics.getMethod("setFont", font).invoke(g, face)
            graphics.getMethod("setRenderingHint", Class.forName("java.awt.RenderingHints\$Key"), Any::class.java)
                .invoke(g, hints.getField("KEY_TEXT_ANTIALIASING").get(null),
                    hints.getField("VALUE_TEXT_ANTIALIAS_ON").get(null))
            if (panelRadius != null) {
                paint(0xfff5dd)
                graphics.getMethod("fillRoundRect", int, int, int, int, int, int)
                    .invoke(g, x - 136, y - 36, 320, 56, panelRadius, panelRadius)
            }
            paint(rgb)
            graphics.getMethod("drawString", String::class.java, int, int).invoke(g, text, x, y)
        } finally {
            graphics.getMethod("dispose").invoke(g)
        }
        return imageClass.getMethod("getRGB", *signature).invoke(image, 0, 0, w, h, null, 0, w) as IntArray
    }

    private fun model(choice: OcrChoice = OcrChoice.ONNX_V6_SMALL,
                      requested: OcrAccelerator = OcrAccelerator.CPU,
                      notify: () -> Unit = {}): MobilePaddleOcr {
        val assets = File("src/main/assets")
        val labels = assets.resolve(choice.asset("dict.txt")).readLines()
        assertEquals(12937, labels.size)
        return MobilePaddleOcr(labels, requested, notifyFallback = notify, choice = choice) { asset ->
            assets.resolve(asset).inputStream().channel.use { it.map(FileChannel.MapMode.READ_ONLY, 0, it.size()) }
        }
    }

    private val s23 = "s23u_story_half_translated_2026-12-30.png"
    private val view = Box(132, 0, 1280, 720)
    private val dialogue = "彼女たちが生きた証"

    @Test fun unavailableAndroidBackendsNotifyOnceAndRunCpuAcrossFrames() {
        for (accelerator in listOf(OcrAccelerator.NPU, OcrAccelerator.GPU)) {
            var notifications = 0
            model(OcrChoice.ONNX_HYBRID_5S, accelerator) { notifications++ }.use { model ->
                for ((w, h) in listOf(960 to 448, 448 to 960, 320 to 192))
                    assertTrue(model.recognize(IntArray(w * h), w, h).isEmpty())
            }
            assertEquals(1, notifications)
        }
    }

    @Test fun hybridUsesAllAvailableCpuTiersForDetectorDynamicDetectorAndRecognizer() {
        val choice = OcrChoice.ONNX_HYBRID_5S
        for (cpuTiers in listOf(OcrTier.cpu(false), OcrTier.cpu(true))) for (qnn in listOf(false, true)) {
            val attempts = mutableListOf<Pair<String, OcrTier>>()
            var tier = OcrTier.CPU_BASIC
            OcrSessions({ AutoCloseable {} }, { _, t -> tier = t }, cpuTiers = cpuTiers,
                detectorTiers = if (qnn) OcrTier.accelerated else null
            ) { file, _ ->
                attempts += choice.asset(file) to tier
                if (!tier.qnn && tier != cpuTiers.last()) throw ai.onnxruntime.OrtException("retry")
                AutoCloseable {}
            }.use { if (qnn) it.dynamicDetector }
            val det = "ocr_5s/det.onnx"
            val cpu = cpuTiers.map { det to it }
            val rec = cpuTiers.map { "ocr_v6_small/rec.onnx" to it }
            assertEquals(if (qnn) listOf(det to OcrTier.QNN_ALL) + rec + cpu else cpu + rec, attempts)
        }
    }

    @Test fun hybridRejectsNonfiniteCpuAndDynamicMapsAndLogsOnlySafeDetails() {
        val choice = OcrChoice.ONNX_HYBRID_5S
        for (active in listOf(OcrAccelerator.CPU, OcrAccelerator.NPU)) {
            val pair = OcrSessions({ AutoCloseable {} }, { _, _ -> }, cpuTiers = OcrTier.cpu(true),
                detectorTiers = if (active == OcrAccelerator.CPU) null else OcrTier.accelerated
            ) { _, _ -> AutoCloseable {} }
            DetectorSessions(pair, active, { error("unexpected fallback") }, { fail() }).use { sessions ->
                val failure = assertThrows(IllegalStateException::class.java) {
                    sessions.detect(2, 1) { _, _, _ -> floatArrayOf(0f, Float.NaN) }
                }
                assertEquals("ocr detector failed choice=onnx_5s stage=runtime error=IllegalStateException nonfinite_output",
                    detectorFailureLog(choice, failure))
                assertEquals(active, sessions.resolved)
            }
        }
        val wrapped = OcrInitException(IllegalStateException("EP_FAIL /private/model.onnx\nQNN"))
        assertEquals("ocr detector failed choice=onnx_5s stage=runtime error=IllegalStateException EP_FAIL",
            detectorFailureLog(choice, wrapped))
    }

    @Test fun nonfiniteBlankOrLowScoreInvalidatesWholeCtcLine() {
        val decoder = CtcDecoder(listOf("字"))
        val box = Box(0, 0, 10, 10)
        val scores = floatArrayOf(.1f, .9f, 0f, .9f, .1f, 0f)
        assertEquals("字", decoder.decode(scores, 2, box)?.text)
        for (i in scores.indices) assertNull(decoder.decode(scores.clone().also { it[i] = Float.NaN }, 2, box))
    }

    @Test fun syntheticHomeProbesRequireIndependentNavigationAndCtcEvidence() {
        val inputs = listOf(Line("光の間", 209, 657, 63, 30), Line("ガチャ", 918, 662, 62, 30),
            Line("クエスト", 1263, 661, 79, 24), Line("章スタ", 1221, 240, 67, 27))
        assertEquals(960 to 448, detectorSize(1544, 720))
        assertTrue(homeProbes(inputs.take(1), 1544, 720).isEmpty())
        val probes = homeProbes(inputs, 1544, 720)
        assertEquals(listOf("プレイヤーマッチ", "ユニオン", "ショップ", "パーティ", null), probes.map { it.label })
        for (p in probes) {
            val box = p.box
            val good = Line(p.label ?: "３章スター", box.x, box.y, box.w, box.h, .94f)
            assertEquals(p.label ?: "3章スタート", p.accept(good)?.text)
            assertNull(p.accept(good.copy(text = "魔法少女")))
            assertNull(p.accept(good.copy(confidence = .5f)))
        }
    }

    @Test fun chapterMayPrecedeNavigationOnlyWithIndependentHomeEvidence() {
        val stamina = Line("92/21", 734, 19, 64, 30, .995f)
        val max = Line("Max", 828, 19, 50, 29, .998f)
        val event = Line("あと13日", 225, 286, 77, 27, .986f)
        val fragment = Line("章スタ", 1222, 242, 65, 24, .999f)
        fun probes(vararg rows: Line) = homeProbes(rows.toList(), 1544, 720)
        for (detail in listOf(max, event)) {
            for (text in listOf("章ス", "章スタ")) {
                val probe = probes(stamina, detail, fragment.copy(text = text)).single()
                assertNull(probe.label)
                assertEquals(Box(1198, 238, 132, 31), probe.box)
                assertEquals("3章スタート", probe.accept(Line("3章スタート", 1198, 238, 132, 31, .9577f))?.text)
                assertNull(probe.accept(fragment))
            }
            assertTrue(probes(detail, fragment).isEmpty())
            assertTrue(probes(stamina.copy(y = 480), detail, fragment).isEmpty())
            assertTrue(probes(stamina, detail, fragment.copy(x = 340)).isEmpty())
            assertTrue(probes(stamina, detail, fragment.copy(text = "3章スタート")).isEmpty())
            assertTrue(probes(stamina, detail.copy(confidence = .4f), fragment).isEmpty())
        }
        assertTrue(probes(stamina, fragment).isEmpty())
        assertTrue(probes(max, event, fragment).isEmpty())
    }

    @Test fun chapterFragmentsAndPlayerMatchVariantsNeedTheVerifiedHomeSlot() {
        for ((w, h) in listOf(1544 to 720, 1280 to 720, 1920 to 1080)) {
            fun line(text: String, dx: Int, y: Int) =
                Line(text, w / 2 + (dx - 30) * h / 720, (y - 12) * h / 720, 60 * h / 720, 24 * h / 720)
            val links = listOf(line("光の間", -531, 675), line("ガチャ", 177, 675))
            val fragment = line("3章ス", 476, 253)
            assertTrue(homeProbes(links.take(1) + fragment, w, h).isEmpty())
            assertTrue(homeProbes(links.map { it.copy(y = 100) } + fragment, w, h).isEmpty())
            val probes = homeProbes(links + fragment, w, h)
            val chapter = probes.single { it.label == null }
            assertEquals(w / 2 + 426 * h / 720, chapter.box.x)
            assertEquals("3章スタート", chapter.accept(fragment.copy(text = "3章スタート", confidence = .9317f))?.text)
            assertNull(chapter.accept(fragment))
            val player = probes.single { it.label == "プレイヤーマッチ" }
            for (variant in listOf("プレイヤーマッ", "プレイヤーマッテ")) {
                val match = line(variant, -354, 675).copy(confidence = .9529f)
                assertEquals("プレイヤーマッチ", player.accept(match)?.text)
                assertNull(player.accept(match.copy(confidence = .89f)))
                assertNull(probes.single { it.label == "ユニオン" }.accept(match))
            }
        }
    }

    @Test fun bundledDetectorsHandleSyntheticFramesAndCancellationWithoutLocalImages() {
        for (choice in listOf(OcrChoice.ONNX_HYBRID_5S, OcrChoice.ONNX_V6_SMALL)) model(choice).use { model ->
            val (w, h) = 960 to 448
            val pixels = IntArray(w * h) { 0x292939 }
            assertTrue(model.recognize(pixels, w, h).isEmpty())
            val frame = render(pixels, w, h, "その日", 420, 245, 32, 0xffffff)
            model.paired(frame, w, h, "synthetic").requireLine("その日")
            var checks = 0
            assertTrue(model.recognize(frame, w, h) { ++checks == 1 }.isEmpty())
            assertEquals(2, checks)
        }
    }

    @Test fun hybridUsesOnly5sDetectorAndReadsS23Story() {
        val choice = OcrChoice.ONNX_HYBRID_5S
        assertEquals("ocr_5s/det.onnx", choice.asset("det.onnx"))
        for (file in listOf("dict.txt", "rec.onnx"))
            assertEquals(OcrChoice.ONNX_V6_SMALL.asset(file), choice.asset(file))
        model(choice).use { model ->
            assertTrue(model.recognize(IntArray(320 * 192), 320, 192).isEmpty())
            val image = fixture(s23)
            val (w, h) = image.size
            val lines = model.paired(image.capture(), w, h, "5s")
            assertTrue(lines.requireLine(dialogue).y > h * .75)
        }
    }

    @Test fun qnnProfileMustShowActualExecution() {
        val profile = File.createTempFile("ocr", ".json")
        try {
            profile.writeText("""[{"cat":"Session","args":{"provider":"QNNExecutionProvider"}},
                {"cat":"Node","name":"QNNExecutionProvider_QNN_123_1_kernel_time","args":{"provider":"CPUExecutionProvider"}}]""")
            assertFalse(usedQnn(profile))
            profile.writeText("""[{"cat" : "Node","name" : "Conv_1_kernel_time","args":{"provider": "QNNExecutionProvider"}}]""")
            assertTrue(usedQnn(profile))
            profile.writeText("""[{"cat":"Node","name":"QNNExecutionProvider_QNN_123_1_kernel_time","args":{}}]""")
            assertTrue(usedQnn(profile))
        } finally { profile.delete() }
    }

    @Test fun profileRequiresOneCompleteArrayWithNoTrailingGarbage() {
        val profile = File.createTempFile("ocr", ".json")
        val valid = """[{"cat":"Node","args":{"provider":"QNNExecutionProvider"}}]"""
        try {
            for (text in listOf("$valid trailing", "$valid []", valid.dropLast(1), "{}", "$valid\u0000text")) {
                profile.writeText(text)
                assertFalse(usedQnn(profile))
            }
            profile.writeText("$valid \r\n\t")
            assertTrue(usedQnn(profile))
        } finally { profile.delete() }
    }

    @Test fun profileRejectsTrailingCommentsAndAcceptsOnlyJsonWhitespace() {
        val profile = File.createTempFile("ocr", ".json")
        val valid = """[{"cat":"Node","args":{"provider":"QNNExecutionProvider"}}]"""
        try {
            for (suffix in listOf(" //garbage", " /*comment*/", "\r\n#comment", "\u000c", "\u0000")) {
                profile.writeText(valid + suffix)
                assertFalse(usedQnn(profile))
            }
            profile.writeText(valid + " \r\n\t ")
            assertTrue(usedQnn(profile))
        } finally { profile.delete() }
    }

    @Test fun fixedWarmupProducesFiniteMatchingPinnedAndUnpinnedOutputsAndProfile() {
        val env = OrtEnvironment.getEnvironment()
        val size = QNN_WIDTH * QNN_HEIGHT
        val shape = longArrayOf(1, 1, QNN_HEIGHT.toLong(), QNN_WIDTH.toLong())
        val inputShape = shape.copyOf().apply { this[1] = 3 }
        fun direct(length: Int): FloatBuffer =
            ByteBuffer.allocateDirect(length * Float.SIZE_BYTES).order(ByteOrder.nativeOrder()).asFloatBuffer()
        for (choice in listOf(OcrChoice.ONNX_V6_SMALL, OcrChoice.ONNX_HYBRID_5S)) {
            val dir = Files.createTempDirectory("warmup-").toFile()
            try {
                val model = File("src/main/assets", choice.asset("det.onnx"))
                OrtSession.SessionOptions().use { options ->
                    configureCpuThreads(options, false)
                    options.setDeterministicCompute(true)
                    options.setOptimizationLevel(OrtSession.SessionOptions.OptLevel.ALL_OPT)
                    fixDetectorShape(options)
                    options.enableProfiling(dir.resolve("warmup").absolutePath)
                    env.createSession(model.absolutePath, options).use { session ->
                        val output = direct(size)
                        OnnxTensor.createTensor(env, direct(3 * size), inputShape).use { x ->
                            val inputs = mapOf("x" to x)
                            OnnxTensor.createTensor(env, output, shape).use { y ->
                                session.run(inputs, mapOf("fetch_name_0" to y)).close()
                            }
                            output.rewind()
                            val pinned = FloatArray(size).also { output.get(it) }
                            assertTrue(pinned.all { it.isFinite() })
                            session.run(inputs).use { result ->
                                val tensor = result[0] as OnnxTensor
                                assertArrayEquals(shape, tensor.info.shape)
                                val unpinned = FloatArray(size).also { tensor.floatBuffer.get(it) }
                                assertTrue(unpinned.all { it.isFinite() })
                                assertArrayEquals(pinned, unpinned, 0f)
                            }
                        }
                        val reported = session.endProfiling()
                        assertTrue(File(reported).isAbsolute)
                        val profile = warmupProfile(dir, reported)
                        assertTrue(profile.readText().contains("CPUExecutionProvider"))
                        assertFalse(usedQnn(profile))
                    }
                }
            } finally { dir.deleteRecursively() }
        }
    }

    @Test fun bothDetectorsResolveToTheS23WarmupShape() {
        for (choice in listOf(OcrChoice.ONNX_V6_SMALL, OcrChoice.ONNX_HYBRID_5S)) {
            val model = File("src/main/assets", choice.asset("det.onnx"))
            OrtSession.SessionOptions().use { options ->
                options.setIntraOpNumThreads(4)
                fixDetectorShape(options)
                OrtEnvironment.getEnvironment().createSession(model.absolutePath, options).use { session ->
                    val input = session.inputInfo.getValue("x").info as TensorInfo
                    assertArrayEquals(longArrayOf(1, 3, 448, 960), input.shape)
                }
            }
        }
    }

    private fun List<Line>.requireLine(expected: String): Line {
        val line = singleOrNull { it.text == expected }
        assertTrue("Missing $expected in $this", line != null && line.confidence >= .52f)
        return requireNotNull(line)
    }

    private fun MobilePaddleOcr.paired(input: IntArray, w: Int, h: Int, tag: String): List<Line> {
        val single = recognize(input, w, h, batchLimit = 1)
        val batched = recognize(input, w, h)
        // Line equality includes text, bounds and exact Float confidence, in detector order.
        assertEquals(tag, single, batched)
        return batched
    }

    @Test fun bundledModelsRunOnHostAndReadStoryWhenFixtureAvailable() {
        model().use { model ->
            assertTrue(model.recognize(IntArray(320 * 192), 320, 192).isEmpty())
            val image = fixture(s23)
            val original = model.paired(image.argb, image.w, image.h, "original")
            original.requireLine(dialogue)
            assertEquals(original.sortedBy { it.y }, original)
            assertTrue(original.all { it.x >= 0 && it.y >= 0 &&
                it.x + it.width <= image.w && it.y + it.height <= image.h })
            val (w, h) = image.size
            val capture = image.capture()
            val lines = model.paired(capture, w, h, "s23")
            lines.requireLine("AUTO")
            assertTrue(lines.requireLine(dialogue).y > h * .75)
            // Cancel before any model work, then between detection and recognition.
            assertTrue(model.recognize(IntArray(0), w, h) { false }.isEmpty())
            var checks = 0
            assertTrue(model.recognize(capture, w, h) { ++checks == 1 }.isEmpty())
            assertEquals(2, checks)
            repeat(3) { model.recognize(capture, w, h) }
            val ms = List(11) { kotlin.system.measureNanoTime { model.recognize(capture, w, h) } / 1e6 }
            println("Host ORT providers ${ai.onnxruntime.OrtEnvironment.getAvailableProviders()}")
            println("S23 ${w}x$h median batched=${ms.sorted()[5]} ms $lines")
        }
    }

    @Test fun shortAntialiasedTextAndDialogueAreReadTogether() {
        val image = fixture(s23)
        val (w, h) = image.size
        val capture = image.capture()
        model().use { model ->
            fun checkText(text: String, x: Int, y: Int, size: Int, color: Int,
                          background: Int? = null, panelRadius: Int? = null): List<Line> {
                val frame = if (background == null) capture else capture.copyOf().also {
                    for (row in 0 until 450) it.fill(background, row * w + view.x, row * w + view.right)
                }
                val input = render(frame, w, h, text, view.x + x, y, size, color, panelRadius)
                val tag = "$text y=$y ink=${color.toString(16)} bg=${background?.toString(16)} panel=$panelRadius"
                val result = model.paired(input, w, h, tag)
                result.requireLine(dialogue)
                return result
            }
            for (y in 340..350) checkText("そして", 604, y, 24, 0xffffff).requireLine("そして")
            for (y in 346..368) for (radius in listOf(56, 0)) {
                checkText("はい", 616, y, 24, 0x503939, panelRadius = radius).requireLine("はい")
            }
            for (bg in listOf(null, 0x999999, 0x909090, 0x000000)) {
                checkText("第1話", 40, 48, 32, 0xffcc66, bg).requireLine("第1話")
            }
            for (bg in listOf(null, 0xc0c0c0, 0x909090, 0x000000)) {
                for (y in listOf(343, 345)) {
                    checkText("その日", 604, y, 24, 0xffffff, bg).requireLine("その日")
                    val faded = checkText("そして", 604, y, 24, 0xd8d8d8, bg)
                    // The stock detector misses light gray on light gray and the
                    // original scene at y=345. Those still require exact batch parity.
                    if (bg != 0xc0c0c0 && (bg != null || y == 343)) faded.requireLine("そして")
                }
            }
        }
    }

    @Test fun sideBySideChoicesAreNotDuplicated() {
        val image = fixture(s23)
        val (w, h) = image.size
        model().use { model ->
            for (gap in listOf(24, 40, 60, 80, 120)) {
                val frame = image.capture()
                for (row in 300 until 370) frame.fill(0xfff5dd, row * w + 520, row * w + 1024)
                val left = render(frame, w, h, "はい", w / 2 - gap / 2 - 48, 345, 24, 0x503939)
                val input = render(left, w, h, "いえ", w / 2 + gap / 2, 345, 24, 0x503939)
                val lines = model.paired(input, w, h, "choice gap $gap")
                lines.requireLine(dialogue)
                val choices = lines.filter { it.y in 300..365 }.map { it.text }
                // The stock detector may group closely spaced choices as one
                // line. Never add a joined copy over two separate detections.
                assertEquals("gap $gap", "はいいえ", choices.joinToString(""))
                if (gap >= 60) assertEquals(listOf("はい", "いえ"), choices)
            }
        }
    }

    @Test fun portraitJapaneseText() {
        val w = 560
        val h = 840
        val pixels = render(IntArray(w * h) { 0x292939 }, w, h, "その日", 246, 405, 24, 0xffffff)
        model().use { model ->
            val result = model.paired(pixels, w, h, "portrait")
            val line = result.requireLine("その日")
            assertTrue(line.x in 230..250 && line.y in 365..390)
        }
    }

    @Test fun outdoorStoryPreservesFullFrameSpeakerAndDialogue() {
        val image = fixture("story_emiri_gasagasa_raw_2026-12-30.jpg")
        val (w, h) = image.size
        model().use { model ->
            val lines = model.paired(image.capture(), w, h, "emiri")
            val speaker = lines.requireLine("木崎衣美里")
            val text = lines.single { it.text.startsWith("ガサガサ") }
            assertTrue(text.text == "ガサガサってやつ！" || text.text == "ガサガサってやっ！")
            assertTrue(speaker.y < text.y)
        }
    }

    @Test fun chapterRecoveryChecksNormalizedDigitsConfidenceAndOverlap() {
        val probe = HomeProbe(Box(1198, 238, 132, 31), null)
        val candidate = Line("３章スター＞", 1198, 238, 132, 31, .94f)
        val original = Line("３章スタ", 1221, 240, 67, 27, .88f)
        val nearby = original.copy(text = "イベント", confidence = .99f)
        for (protected in listOf(original.copy(text = "３章スタート＞", confidence = .99f),
            original.copy(text = "４章スタ"), original.copy(confidence = .98f), original.copy(x = 1325))) {
            val rows = mutableListOf(protected, nearby)
            probe.merge(rows, candidate)
            assertEquals(listOf(protected, nearby), rows)
        }
        val rows = mutableListOf(original, nearby)
        probe.merge(rows, candidate)
        assertEquals(listOf(nearby, candidate.copy(text = "3章スタート")), rows)
        val links = listOf(Line("光の間", 209, 657, 63, 30), Line("ガチャ", 918, 662, 62, 30))
        assertTrue(homeProbes(links + original.copy(text = "３章スタート ＞"), 1544, 720).none { it.label == null })
    }

    @Test fun splitChapterDigitsMustAgreeWithTheRecoveredNumber() {
        val probe = HomeProbe(Box(1198, 238, 132, 31), null)
        val candidate = Line("4章スタート", 1198, 238, 132, 31, .98f)
        val fragment = Line("章スタ", 1221, 241, 67, 25, .86f)
        val prefix = Line("３", 1201, 240, 17, 26, .96f)
        for (original in listOf(prefix, prefix.copy(text = "3"), prefix.copy(text = "１３"),
            prefix.copy(x = 1184), prefix.copy(text = "4", confidence = .99f))) {
            val rows = mutableListOf(original, fragment)
            probe.merge(rows, candidate)
            assertEquals(listOf(original, fragment), rows)
        }
        val otherRow = prefix.copy(y = 205)
        val unrelated = prefix.copy(x = 1290)
        val rows = mutableListOf(otherRow, unrelated, prefix.copy(text = "４"), fragment)
        probe.merge(rows, candidate)
        assertEquals(listOf(otherRow, unrelated, candidate), rows)
    }

    @Test fun splitTensDigitCannotBeDroppedFromChapterRecovery() {
        val probe = HomeProbe(Box(1198, 238, 132, 31), null)
        val candidate = Line("2章スタート", 1198, 238, 132, 31, .98f)
        for ((digit, rest) in listOf("1" to "２章スタ", "１" to "2章スタ")) {
            val prefix = Line(digit, 1201, 240, 17, 26, .96f)
            val fragment = Line(rest, 1221, 241, 82, 25, .86f)
            val rows = mutableListOf(fragment, prefix)
            probe.merge(rows, candidate)
            assertEquals(listOf(fragment, prefix), rows)
            probe.merge(rows, candidate.copy(text = "１２章スター"))
            assertEquals(listOf(candidate.copy(text = "12章スタート")), rows)
            val otherRow = prefix.copy(y = 205)
            val separate = mutableListOf(otherRow, fragment)
            probe.merge(separate, candidate)
            assertEquals(listOf(otherRow, candidate), separate)
        }
    }
}
