package dev.miltkozi.madodra

import java.io.File
import java.nio.channels.FileChannel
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

    @Test fun enginePreferenceRoundTripsAndDefaultsForOldOrDamagedSettings() {
        val persisted = mutableMapOf<String, Any>()
        fun read() = PreferenceReader { persisted }
        assertEquals(OcrChoice.MLKIT, read().ocrEngine)
        assertEquals("mlkit", OcrChoice.MLKIT.key)
        assertEquals("onnx_v6_small", OcrChoice.ONNX_V6_SMALL.key)
        for (choice in OcrChoice.entries) {
            persisted[OcrChoice.PREFERENCE] = choice.key
            assertEquals(choice, read().ocrEngine)
        }
        persisted["ocr_engine"] = "unsupported"
        assertEquals(OcrChoice.MLKIT, read().ocrEngine)
        persisted["ocr_engine"] = false
        val reader = read()
        assertEquals(OcrChoice.MLKIT, reader.ocrEngine)
        assertTrue(reader.damaged)
    }

    @Test fun bundledModelsRunOnHostAndReadStoryWhenFixtureAvailable() {
        val assets = File("src/main/assets/ocr_v6_small")
        val labels = assets.resolve("dict.txt").readLines()
        assertEquals(12937, labels.size)
        MobilePaddleOcr(labels) { file ->
            assets.resolve(file).inputStream().channel.use { it.map(FileChannel.MapMode.READ_ONLY, 0, it.size()) }
        }.use { model ->
            assertTrue(model.recognize(IntArray(320 * 192), 320, 192).isEmpty())
            val fixture = File("../../qa/s23u_story_half_translated_2026-12-30.png")
            if (!fixture.isFile) return
            // The Android test compile classpath omits the host JDK's ImageIO.
            val image = Class.forName("javax.imageio.ImageIO").getMethod("read", File::class.java).invoke(null, fixture)
            val w = image.javaClass.getMethod("getWidth").invoke(image) as Int
            val h = image.javaClass.getMethod("getHeight").invoke(image) as Int
            val int = Integer.TYPE
            val argb = image.javaClass.getMethod("getRGB", int, int, int, int, IntArray::class.java, int, int)
                .invoke(image, 0, 0, w, h, null, 0, w) as IntArray
            val lines = model.recognize(argb, w, h)
            assertTrue(lines.toString(), lines.any { it.text.contains("彼女たちが生きた証") && it.confidence >= .52f })
            assertEquals(lines.sortedBy { it.y }, lines)
            assertTrue(lines.all { it.x >= 0 && it.y >= 0 && it.x + it.width <= w && it.y + it.height <= h })
            // Repeat on the same sessions and buffers at the pipeline's capture size.
            val (cw, ch) = captureSize(w, h)
            val capture = IntArray(cw * ch) { i -> argb[(i / cw * h / ch) * w + i % cw * w / cw] }
            val mobile = model.recognize(capture, cw, ch)
            val lower = mobile.singleOrNull { it.text.contains("彼女たちが生きた証") }
            assertTrue(mobile.toString(), lower != null && lower.confidence >= .52f && lower.y > ch * .75)
            println("S23 story fixture verified at ${w}x$h and ${cw}x$ch")
        }
    }
}
