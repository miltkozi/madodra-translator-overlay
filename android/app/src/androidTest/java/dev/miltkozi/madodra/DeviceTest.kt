package dev.miltkozi.madodra

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.os.Bundle
import android.app.ForegroundServiceStartNotAllowedException
import com.google.android.gms.tasks.TaskCompletionSource
import java.util.concurrent.Executors
import java.util.concurrent.Semaphore
import java.util.concurrent.TimeUnit
import java.util.concurrent.TimeoutException
import android.os.SystemClock
import android.view.View
import android.view.ViewGroup
import android.widget.TextView
import androidx.test.core.app.ActivityScenario
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.Assert.*
import org.junit.Test
import org.junit.runner.RunWith
import java.nio.ByteBuffer
import java.util.Locale
import javax.crypto.AEADBadTagException

@RunWith(AndroidJUnit4::class)
class DeviceTest {
    private val instrumentation = InstrumentationRegistry.getInstrumentation()
    private val context = instrumentation.targetContext
    private val glossary by lazy { MobileCore.bundled(context) }
    private val frame by lazy {
        ByteBuffer.allocateDirect(960 * 540 * 4).apply {
            repeat(960 * 540) { putInt(0x404040ff) }
            flip()
        }
    }

    private fun MobileCore.ticket(ui: Boolean): Long {
        configure(if (ui) CoreMode.UI else CoreMode.STORY)
        assertEquals(0L, ingest(frame, 960, 540, 3840, 4).ticket)
        SystemClock.sleep(300)
        return ingest(frame, 960, 540, 3840, 4).ticket.also { assertTrue(it > 0) }
    }

    @Test fun bundledSelfTest() = MobileCore().use { core ->
        core.load(glossary)
        assertEquals(1052, core.selfTest(glossary))
    }

    @Test fun directBufferBoundsAndLifecycle() {
        val core = MobileCore()
        core.use {
            assertThrows(IllegalArgumentException::class.java) { core.ingest(ByteBuffer.allocate(3840 * 540), 960, 540, 3840, 4) }
            assertThrows(IllegalArgumentException::class.java) { core.ingest(frame, 960, 540, 3840, 3) }
            assertThrows(IllegalArgumentException::class.java) { core.ingest(frame, 960, 540, Int.MAX_VALUE, 4) }
            frame.limit(frame.capacity() - 1)
            assertThrows(IllegalArgumentException::class.java) { core.ingest(frame, 960, 540, 3840, 4) }
            val padded = ByteBuffer.allocateDirect(539 * 5800 + 959 * 6 + 4 + 9).apply { position(9) }
            core.configure(CoreMode.UI, SafeArea(20, 10, 20, 10))
            assertEquals(listOf(20, 10, 920, 520), core.ingest(padded, 960, 540, 5800, 6).viewport)
        }
        core.close()
        assertThrows(IllegalStateException::class.java) { core.reset() }
    }

    @Test fun planeStrideAndBlackDiagnostic() {
        val plane = Plane(3, 2, 20, 6)
        val bytes = ByteBuffer.allocateDirect(36)
        plane.copy(bytes)
        assertTrue(plane.stats().contains("검은 화면"))
        bytes.putInt(32, 0xff0000ff.toInt())
        plane.copy(bytes)
        assertEquals(Color.RED, plane.bitmap().getPixel(2, 1))
        assertTrue(plane.stats().contains("화면 신호"))
        plane.mask(Box(2, 1, 1, 1))
        assertTrue(plane.stats().contains("검은 화면"))
    }

    @Test fun storySpeakerTermsRubyAndNarration() = MobileCore().use { core ->
        core.load(glossary)
        val id = core.ticket(false)
        val rows = listOf(Line("鹿目まどか", 411, 399, 138, 22), Line("まほう", 276, 430, 54, 10),
            Line("魔法少女です。", 269, 443, 422, 27))
        val request = core.submit(id, rows).getJSONArray("requests").getJSONObject(0)
        assertEquals("鹿目まどか：魔法少女です。", request.getString("input"))
        assertTrue(request.getJSONArray("terms").length() >= 2)
        val captions = core.complete(id, listOf("카나메 마도카：마법소녀예요.")).getJSONArray("captions")
        assertEquals(2, captions.length())
        assertEquals("마법소녀예요.", captions.getJSONObject(1).getJSONObject("text").getString("target"))
        val next = core.ticket(false)
        val narration = core.submit(next, listOf(Line("遠い記憶", 350, 250, 260, 28))).getJSONArray("requests")
        assertEquals("遠い記憶", narration.getJSONObject(0).getString("input"))
        core.reset(next)
        assertThrows(IllegalArgumentException::class.java) { core.complete(next, listOf("기억")) }
        Unit
    }

    @Test fun pvpSplitAndRubyGeometry() = MobileCore().use { core ->
        val split = core.submit(core.ticket(true), listOf(Line("条件パーティ12345", 550, 420, 185, 18)))
            .getJSONArray("captions")
        assertEquals(listOf("条件", "パーティ"), split.mapObjects { it.getJSONObject("text").getString("source") })
        val first = split.getJSONObject(0).getJSONArray("erase")
        assertTrue(first.getInt(0) + first.getInt(2) < split.getJSONObject(1).getJSONArray("erase").getInt(0))
        val id = core.ticket(true)
        core.submit(id, listOf(Line("まほう", 325, 157, 60, 10), Line("魔法少女", 300, 170, 150, 26)))
        val c = core.complete(id, listOf("마법소녀")).getJSONArray("captions").getJSONObject(0)
        assertEquals(1, c.getJSONArray("ruby").length())
    }

    @Test fun overrideAndCacheInvalidation() = MobileCore().use { core ->
        core.load(Settings(context).glossary("魔法少女 => 개인 용어"))
        val row = listOf(Line("魔法少女", 300, 170, 150, 26))
        val custom = core.submit(core.ticket(true), row).getJSONArray("captions")
        assertEquals("개인 용어", custom.getJSONObject(0).getJSONObject("text").getString("target"))
        core.load(byteArrayOf())
        val id = core.ticket(true)
        assertEquals(1, core.submit(id, row).getJSONArray("requests").length())
        core.complete(id, listOf("마법소녀 🌟"))
        val cached = core.submit(core.ticket(true), row)
        assertEquals(0, cached.getJSONArray("requests").length())
        assertEquals("마법소녀 🌟", cached.getJSONArray("captions").getJSONObject(0).getJSONObject("text").getString("target"))
        core.clearCache()
        assertEquals(1, core.submit(core.ticket(true), row).getJSONArray("requests").length())
    }

    @Test fun nativeProviderPolicies() = MobileCore().use { core ->
        for (provider in Provider.entries) assertTrue(core.validate(Configuration(provider)).chat.startsWith("/"))
        assertEquals("/api/v1/key", core.validate(Configuration(Provider.OPENAI)).probe)
        val pfn = core.validate(Configuration(Provider.PFN_PLAMO))
        assertEquals("https://api.platform.preferredai.jp:443", pfn.origin)
        assertEquals("/v1/chat/completions", pfn.chat)
        assertEquals(pfn.chat, pfn.probe)
        assertTrue(pfn.needsKey)
        assertEquals(pfn, core.validate(Configuration(Provider.PFN_PLAMO, "")))
        assertEquals("/v2/usage", core.validate(Configuration(Provider.DEEPL, DEEPL_PRO)).probe)
        assertEquals("http://100.127.255.255:80", core.validate(Configuration(Provider.PLAMO, "http://100.127.255.255")).origin)
        for (bad in listOf(Configuration(Provider.PLAMO, "http://100.128.0.1"),
            Configuration(Provider.OPENAI, "http://openrouter.ai"),
            Configuration(Provider.PFN_PLAMO, "http://api.platform.preferredai.jp"),
            Configuration(Provider.PFN_PLAMO, "https://api.platform.preferredai.jp/v1?key=bad"),
            Configuration(Provider.AZURE, region = "bad\r\n"),
            Configuration(Provider.GOOGLE, "https://other.com"))) {
            assertThrows(IllegalArgumentException::class.java) { core.validate(bad) }
        }
    }

    @Test fun keystoreAuthenticatedBinding() {
        val store = KeyStoreSecretStore(context)
        val origin = "https://example.org:443"
        val data = store.encrypt(Provider.OPENAI, origin, "synthetic-test")
        val pfn = store.encrypt(Provider.PFN_PLAMO, origin, "pfn-test")
        assertEquals("pfn-test", store.decrypt(Provider.PFN_PLAMO, origin, pfn))
        assertThrows(AEADBadTagException::class.java) { store.decrypt(Provider.OPENAI, origin, pfn) }
        assertEquals("synthetic-test", store.decrypt(Provider.OPENAI, origin, data))
        assertFalse(data.contentEquals(store.encrypt(Provider.OPENAI, origin, "synthetic-test")))
        assertThrows(AEADBadTagException::class.java) { store.decrypt(Provider.PLAMO, origin, data) }
        assertThrows(AEADBadTagException::class.java) { store.decrypt(Provider.OPENAI, "https://example.org:8443", data) }
    }

    @Test fun legacyCiphertextIsReadableUntilAVersionedSaveSucceeds() {
        val origin = "https://legacy-fixture.invalid:443"
        val provider = Provider.PLAMO
        val base = provider.key + "|" + origin
        val store = KeyStoreSecretStore(context)
        val prefs = context.getSharedPreferences("credentials", 0)
        try {
            val original = store.encrypt(provider, origin, "legacy-test")
            val encoded = android.util.Base64.encodeToString(original, android.util.Base64.NO_WRAP)
            assertTrue(prefs.edit().putString(base, encoded).commit())
            assertEquals("legacy-test", store.read(provider, origin))
            assertEquals(encoded, prefs.getString(base, null))
            store.save(provider, origin, "updated-test")
            assertFalse(prefs.contains(base))
            assertEquals("updated-test", KeyStoreSecretStore(context).read(provider, origin))
        } finally { store.remove(provider, origin) }
    }

    @Test fun persistedSecretAndRemoval() {
        val origin = "https://fixture.invalid:443"
        val store = KeyStoreSecretStore(context)
        try {
            store.save(Provider.PLAMO, origin, "instrumentation-only")
            assertEquals("instrumentation-only", KeyStoreSecretStore(context).read(Provider.PLAMO, origin))
            assertEquals("", store.read(Provider.OPENAI, origin))
            assertFalse(context.getSharedPreferences("credentials", 0).all.values.contains("instrumentation-only"))
        } finally { store.remove(Provider.PLAMO, origin) }
        assertEquals("", store.read(Provider.PLAMO, origin))
    }

    @Test fun finalRgbaPixelNeedsNoTrailingStridePadding() {
        val plane = Plane(3, 2, 16, 6)
        plane.copy(ByteBuffer.wrap(ByteArray(32) { 1 }))
        plane.mask(Box(3, 1, 0, 1))
        plane.mask(Box(8, 1, 2, 1))
        plane.mask(Box(2, 1, 1, 1))
        for (i in 0..31) assertEquals(if (i < 28) 1 else 0, plane.bytes.get(i).toInt())
        plane.mask(Box(0, 0, 3, 2))
        for (i in 0..31) assertEquals(0, plane.bytes.get(i).toInt())
    }

    @Test fun projectionLaunchReportsDeniedPermissionAndBackgroundStart() {
        assertNotNull(launchProjection { throw SecurityException() })
        assertNotNull(launchProjection { throw ForegroundServiceStartNotAllowedException("fixture") })
        assertNull(launchProjection {})
    }

    @Test fun stalledOcrDefersOnlyBitmapAndRecognizerRelease() {
        val signal = TaskCompletionSource<Unit>()
        val completion = OcrCompletion(20)
        val bitmap = Bitmap.createBitmap(8, 8, Bitmap.Config.ARGB_8888)
        val core = MobileCore()
        assertThrows(TimeoutException::class.java) { completion.await(signal.task) }
        var closed = false
        val recognizer = object : OcrEngine {
            override fun recognize(bitmap: Bitmap): List<Line> = emptyList()
            override fun whenIdle(action: () -> Unit) = completion.whenIdle(action)
            override fun close() = whenIdle { closed = true }
        }
        recognizer.whenIdle { bitmap.recycle() }
        closeDrainedWorker(core, recognizer)
        assertFalse(signal.task.isComplete)
        assertThrows(IllegalStateException::class.java) { core.reset() }
        assertFalse(bitmap.isRecycled)
        assertFalse(closed)
        signal.setResult(Unit)
        assertTrue(bitmap.isRecycled)
        assertTrue(closed)
    }

    @Test fun delayedSubtitleTaskKeepsBothPooledBitmapsAliveAfterWorkerShutdown() {
        val signal = TaskCompletionSource<List<Line>>()
        val completion = OcrCompletion(20)
        val capturePool = bitmapPool()
        val scaledPool = bitmapPool()
        val slot = Semaphore(1)
        val worker = Executors.newSingleThreadExecutor()
        val id = CaptureGeneration().apply { select(7) }
        val frame = Plane(64, 32, 272, 4)
        val strip = Box(8, 16, 48, 12)
        lateinit var scaled: Bitmap
        var closed = false
        val recognizer = object : OcrEngine {
            override fun recognize(bitmap: Bitmap): List<Line> {
                scaled = bitmap
                return completion.await(signal.task)
            }
            override fun whenIdle(action: () -> Unit) = completion.whenIdle(action)
            override fun close() = whenIdle { closed = true }
        }
        try {
            val capture = frame.bitmap(strip, capturePool)
            capturePool.release(capture)
            assertSame(capture, frame.bitmap(strip, capturePool))
            slot.acquire()
            val timedOut = worker.submit {
                try {
                    assertThrows(TimeoutException::class.java) {
                        recognizer.recognizeSubtitle(capture, strip, Box(0, 0, 64, 32),
                            pill = true, scaled = scaledPool) { id.valid(7) }
                    }
                } finally {
                    capturePool.releaseWhenIdle(capture, recognizer, slot::release)
                }
            }
            timedOut.get(5, TimeUnit.SECONDS)
            id.invalidate()
            capturePool.discard()
            worker.drainWorker {
                scaledPool.discard()
                recognizer.close()
            }
            assertTrue(worker.awaitTermination(5, TimeUnit.SECONDS))
            assertFalse(capture.isRecycled)
            assertFalse(scaled.isRecycled)
            assertFalse(closed)
            assertFalse(slot.tryAcquire())
            assertThrows(IllegalStateException::class.java) { frame.bitmap(null, capturePool) }
            assertThrows(IllegalStateException::class.java) { scaledPool.acquire(120, 256) }
            signal.setResult(emptyList())
            assertTrue(capture.isRecycled)
            assertTrue(scaled.isRecycled)
            assertTrue(closed)
            assertEquals(1, slot.availablePermits())
            val resized = frame.bitmap(null, capturePool)
            assertEquals(64, resized.width)
            assertNotSame(capture, resized)
            capturePool.release(resized)
        } finally {
            signal.trySetResult(emptyList())
            worker.shutdownNow()
            capturePool.discard()
            scaledPool.discard()
        }
    }

    @Test fun terminalStatusSurvivesRotationAndDetaches() {
        val status = ServiceStatus().apply { receiver = CaptureReceiver(false) }
        ActivityScenario.launch(MainActivity::class.java).use { scenario ->
            scenario.recreate()
            status.finish("화면 공유 중지됨")
            status.finish("중복 전달")
            instrumentation.waitForIdleSync()
            scenario.onActivity {
                assertEquals("화면 공유 중지됨", CaptureReceiver.channel(false).value)
                assertNull(status.receiver)
            }
        }
    }

    @Test fun isolatedDamagedPreferencesRecoverAfterSave() {
        // Keep the phone's live provider, LAN URL and personal glossary out of this fixture.
        val fixture = object : android.content.ContextWrapper(context) {
            override fun getSharedPreferences(name: String, mode: Int) =
                super.getSharedPreferences("instrumentation_" + name, mode)
        }
        val prefs = fixture.getSharedPreferences("translation", 0)
        val old = prefs.all
        val names = listOf("provider", "terms", "remote_plamo.url", "remote_plamo.model", "region",
            OcrChoice.PREFERENCE, OcrAccelerator.PREFERENCE)
        try {
            val edit = prefs.edit()
            names.forEach { edit.putBoolean(it, true) }
            assertTrue(edit.commit())
            val settings = Settings(fixture)
            assertEquals(Configuration(Provider.PLAMO), settings.configuration())
            assertEquals("", settings.overrides)
            assertEquals(OcrChoice.ONNX_V6_SMALL, settings.ocrEngine)
            assertEquals(OcrAccelerator.CPU, settings.ocrAccelerator)
            assertTrue(settings.needsRepair)
            settings.save(Configuration(Provider.PLAMO), "", "", OcrChoice.ONNX_V6_SMALL)
            val saved = Settings(fixture)
            assertEquals(OcrChoice.ONNX_V6_SMALL, saved.ocrEngine)
            assertFalse(saved.apply { configuration(); overrides }.needsRepair)
            saved.save(Configuration(Provider.PLAMO), "", "", OcrChoice.ONNX_HYBRID_5S, OcrAccelerator.NPU)
            assertEquals(OcrChoice.ONNX_HYBRID_5S, Settings(fixture).ocrEngine)
            assertEquals(OcrAccelerator.NPU, Settings(fixture).ocrAccelerator)
            saved.save(Configuration(Provider.PLAMO), "", "", OcrChoice.MLKIT, OcrAccelerator.GPU)
            assertEquals(OcrAccelerator.GPU, Settings(fixture).ocrAccelerator)
            assertEquals(OcrChoice.MLKIT, Settings(fixture).ocrEngine)
            assertTrue(saved.serverState(saved.configuration()).ready)
            saved.saveAdvanced("", saved.recommended)
            saved.saveServer(Configuration(Provider.PLAMO), "")
            assertFalse(prefs.contains(OcrChoice.PREFERENCE))
            assertFalse(prefs.contains(OcrAccelerator.PREFERENCE))
            assertEquals(saved.recommended, Settings(fixture).selection)
        } finally {
            val edit = prefs.edit()
            names.forEach { key ->
                val previous = old[key]
                if (previous is String) edit.putString(key, previous) else edit.remove(key)
            }
            edit.commit()
        }
    }

    @Test fun nativeModelsRoutePreservesServerPrefix() = MobileCore().use { core ->
        val config = Configuration(Provider.PLAMO, "http://192.168.0.1/proxy/v1")
        assertEquals("/proxy/v1/models", core.validate(config).models)
    }

    @Test fun blankPillIsTransparentAndNonTouchableUntilRestoreOrTeardown() {
        val params = overlayParams(-2, -2, true)
        val originalFlags = params.flags
        val originalAlpha = params.alpha
        val noTouch = android.view.WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
        var updates = 0
        val blanking = PillBlanking(params) { updates++ }
        repeat(2) { attempt ->
            blanking.blank()
            blanking.blank() // mode switch and commit preparation must preserve the original values
            assertEquals(originalFlags or noTouch, params.flags)
            assertEquals(0f, params.alpha, 0f)
            if (attempt == 0) blanking.restore() else blanking.close()
            assertEquals(originalFlags, params.flags)
            assertEquals(originalAlpha, params.alpha, 0f)
        }
        assertEquals(4, updates)
    }

    @Test fun overlayTouchFlags() {
        val params = overlayParams(-1, -1, false)
        assertTrue(params.flags and android.view.WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE != 0)
        assertEquals(0.79f, params.alpha, 0f)
        assertTrue(params.alpha < 0.80f)
    }

    @Test fun noteLandscapeViewportAndDialogue() = MobileCore().use { core ->
        val width = 2280
        val height = 1080
        val rgba = ByteBuffer.allocateDirect(width * height * 4)
        val row = ByteArray(width * 4) { i -> if (i % 4 == 3) -1 else 64 }
        repeat(height) { rgba.put(row) }
        rgba.rewind()
        core.configure(CoreMode.STORY, SafeArea(85, 0, 0, 0).storyInsets(width, height), 16.0 / 9)
        fun ingest() = core.ingest(rgba, width, height, width * 4, 4)
        assertEquals(listOf(180, 0, 1920, 1080), ingest().viewport)
        SystemClock.sleep(300)
        val batch = core.submit(ingest().ticket, listOf(Line("また明日。", 640, 884, 600, 48)))
        assertEquals("また明日。", batch.getJSONArray("requests").getJSONObject(0).getString("input"))
    }

    @Test fun noteModalUsesCompensatedFullBounds() {
        val bitmap = Bitmap.createBitmap(2280, 1080, Bitmap.Config.ARGB_8888)
        val brown = 0xff302b29.toInt()
        bitmap.eraseColor(brown)
        bitmap.setPixel(919, 447, Color.WHITE)
        val data = org.json.JSONArray("""[{"text":{"target":"폴란드"},"placement":[788,440,92,20],
            "erase":[751,434,170,29],"lines":[[749,437,179,25]],"ruby":[]}]""")
        val scan = OverlayExclusion(Mode.SCAN_PENDING, requested = true)
        scan.committed(true)
        scan.committed(false)
        assertTrue(scan.takeFrame())
        val caption = readCaptions(data, bitmap, scan.inPlace).single()
        val target = eraseTarget(brown)
        assertEquals(0xff363636.toInt(), target)
        assertEquals(target, caption.background)
        assertEquals(Box(744, 432, 189, 33), caption.placement)
        val patch = requireNotNull(caption.patch)
        val whitePaint = compensatedColor(target, Color.WHITE)
        assertEquals(0xff010101.toInt(), whitePaint)
        assertEquals(whitePaint, patch.getPixel(919 - caption.placement.x, 447 - caption.placement.y))
        assertEquals(compensatedColor(target, brown), patch.getPixel(1, 1))
        bitmap.recycle()
    }

    @Test fun renderUsesSourceGlyphHeightAndProtectsExpAfterProjection() {
        instrumentation.runOnMainSync {
            val bitmap = Bitmap.createBitmap(1280, 720, Bitmap.Config.ARGB_8888)
            bitmap.eraseColor(0xffefefef.toInt())
            val output = Bitmap.createBitmap(2316, 1080, Bitmap.Config.ARGB_8888)
            val view = CaptionView(context)
            view.layout(0, 0, 2316, 1080)
            view.captureArea = CaptureArea(2316, 1080, 1920, 1080)
            view.sourceSize(1280, 720)
            view.inPlace = true
            view.mode = Mode.AUTO
            fun draw(size: Int): Int {
                val rows = org.json.JSONArray("""[{"text":{"target":"이름"},"placement":[100,100,180,44],
                    "erase":[100,100,180,40],"lines":[[100,100,180,44]],"ruby":[[100,84,60,12]],
                    "eraseBottom":140,"inkHeight":$size,"leading":true,"singleLine":true}]""")
                view.captions = readCaptions(rows, bitmap, true)
                output.eraseColor(Color.TRANSPARENT)
                view.draw(Canvas(output))
                for (x in 330..650) for (y in 210..218) assertEquals(0, output.getPixel(x, y))
                val ink = (150 until 210).filter { y ->
                    (348..500).any { x -> Color.alpha(output.getPixel(x, y)) > 200 && Color.red(output.getPixel(x, y)) < 80 }
                }
                assertTrue(ink.isNotEmpty())
                return ink.last() - ink.first() + 1
            }
            val small = draw(12)
            val large = draw(24)
            assertTrue(small in 13..23 && large in 30..42 && large > small * 1.6)
            output.recycle()
            bitmap.recycle()
        }
    }

    @Test fun renderedMarkerAtWindowOpacityIsRecognized() {
        instrumentation.runOnMainSync {
            val marker = requireNotNull(markerBox(640, 360, SafeArea(24, 0, 0, 0)))
            val ink = Bitmap.createBitmap(640, 360, Bitmap.Config.ARGB_8888)
            val view = CaptionView(context)
            view.layout(0, 0, 640, 360)
            view.marker = marker
            view.draw(Canvas(ink))
            assertTrue(view.drewMarker)
            val composite = Bitmap.createBitmap(640, 360, Bitmap.Config.ARGB_8888)
            composite.eraseColor(Color.DKGRAY)
            val alpha = overlayParams(-1, -1, false).alpha
            Canvas(composite).drawBitmap(ink, 0f, 0f, Paint().apply { this.alpha = (alpha * 255).toInt() })
            val result = inspectMarker(marker, 640, 360, composite::getPixel)
            assertEquals(ExclusionState.FALLBACK_HYBRID, result.state)
            assertEquals(100, result.percent)
            view.marker = null
            composite.eraseColor(Color.DKGRAY)
            view.draw(Canvas(composite))
            assertEquals(ProbeReason.CLEAN, inspectMarker(marker, 640, 360, composite::getPixel).reason)
            ink.recycle()
            composite.recycle()
        }
    }

    @Test fun s23LiveStoryUsesSourceLinesAndNarration() = MobileCore().use { core ->
        val w = 2316
        val h = 1080
        val rgba = ByteBuffer.allocateDirect(w * h * 4)
        val row = ByteArray(w * 4) { if (it % 4 == 3) -1 else 64 }
        repeat(h) { rgba.put(row) }
        rgba.rewind()
        core.load(glossary)
        val bitmap = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        bitmap.eraseColor(Color.DKGRAY)
        fun read(lines: List<Line>, answer: String): List<Caption> {
            core.configure(CoreMode.STORY, SafeArea(92, 0, 0, 0).storyInsets(w, h), 16.0 / 9)
            assertEquals(listOf(198, 0, 1920, 1080), core.ingest(rgba, w, h, w * 4, 4).viewport)
            SystemClock.sleep(300)
            val ticket = core.ingest(rgba, w, h, w * 4, 4).ticket
            core.submit(ticket, lines)
            val data = core.complete(ticket, listOf(answer)).getJSONArray("captions")
            return readCaptions(data, bitmap, inPlace = true, story = true)
        }
        val speech = read(listOf(Line("鹿目まどか", 1020, 798, 276, 44),
            Line("魔法少女です。", 736, 886, 844, 54)), "카나메 마도카：마법소녀예요.")
        assertEquals(2, speech.size)
        assertTrue(speech.all { it.patch != null })
        assertTrue(speech.first().placement.y in 760..820)
        assertTrue(speech.last().placement.y in 860..890)
        val narration = read(listOf(Line("遠い記憶", 898, 500, 520, 56)), "먼 기억").single()
        assertTrue(narration.placement.y in 490..500 && narration.patch != null)
        bitmap.recycle()
    }

    @Test fun autoRoutesModalAndClearsOnTransition() = MobileCore().use { core ->
        fun fill(x: Int, y: Int, w: Int, h: Int, value: Int) {
            for (line in y until y + h) for (col in x until x + w)
                frame.putInt((line * 960 + col) * 4, value)
        }
        fill(0, 0, 960, 540, 0x141414ff)
        fill(131, 61, 698, 418, 0x2c2c2cff)
        fill(260, 408, 205, 45, 0xb0b0b0ff.toInt())
        fill(495, 408, 205, 45, 0xbebebeff.toInt())
        core.configure(CoreMode.AUTO)
        core.ingest(frame, 960, 540, 3840, 4)
        SystemClock.sleep(450)
        val d = core.ingest(frame, 960, 540, 3840, 4)
        assertTrue(d.ui && d.ticket != 0L)
        val requests = core.submit(d.ticket, listOf(Line("キャンセル", 314, 422, 97, 16))).getJSONArray("requests")
        assertFalse(requests.getJSONObject(0).getBoolean("dialogue"))
        core.complete(d.ticket, listOf("취소"))
        assertEquals(0L, core.ingest(frame, 960, 540, 3840, 4).ticket)
        fill(0, 0, 960, 540, 255)
        val transition = core.ingest(frame, 960, 540, 3840, 4)
        assertTrue(transition.clear && transition.ticket == 0L)
    }

    @Test fun liveUiKeepsStableFrameAndInvalidatesOnChange() = MobileCore().use { core ->
        val id = core.ticket(true)
        val batch = core.submit(id, listOf(Line("条件パーティ12345", 550, 420, 185, 18)))
        assertEquals(2, batch.getJSONArray("captions").length())
        val stable = core.ingest(frame, 960, 540, 3840, 4)
        assertFalse(stable.clear)
        assertEquals(0L, stable.ticket)
        for (y in 60 until 480) for (x in 100 until 850)
            frame.putInt((y * 960 + x) * 4, 0x909090ff.toInt())
        assertTrue(core.ingest(frame, 960, 540, 3840, 4).clear)
    }

    @Test fun laterGripDetectionCanRevokeVerification() {
        val p = Plane(640, 360, 2560, 4)
        val grip = Box(20, 20, 32, 40)
        assertEquals(false, gripCaptured(p, grip, 640, 360))
        for ((i, color) in gripColors.withIndex()) {
            for (x in 34..38) for (y in 28..32) {
                val offset = (y + i * 10) * p.row + x * p.pixel
                p.bytes.putInt(offset, (color shl 8) or 255)
            }
        }
        assertEquals(true, gripCaptured(p, grip, 640, 360))
    }

    @Test fun pinkJapaneseMovieStrip() {
        val strip = Box(183, 626, 1178, 80)
        val bitmap = Bitmap.createBitmap(strip.w, strip.h, Bitmap.Config.ARGB_8888)
        bitmap.eraseColor(Color.BLACK)
        val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.rgb(233, 202, 218)
            textLocale = Locale.JAPANESE
            textSize = 22f
            textAlign = Paint.Align.CENTER
            typeface = android.graphics.Typeface.SERIF
        }
        Canvas(bitmap).drawText("急がないと…", strip.w / 2f, 54f, paint)
        val lines = MlKitJapaneseOcrEngine().use {
            it.recognizeSubtitle(bitmap, strip, Box(132, 0, 1280, 720)) { true }.lines
        }
        assertTrue(lines.any { it.text.contains("ないと") && it.y in 648..667 &&
            it.x < 772 && it.x + it.width > 772 && it.height >= 12 })
    }

    @Test fun whiteJapaneseMoviePill() {
        val strip = Box(604, 628, 334, 44)
        val bitmap = Bitmap.createBitmap(strip.w, strip.h, Bitmap.Config.ARGB_8888)
        bitmap.eraseColor(Color.rgb(35, 33, 34))
        val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            textLocale = Locale.JAPANESE
            textSize = 25f
            textAlign = Paint.Align.CENTER
        }
        Canvas(bitmap).drawText("彼女１人では荷が重すぎた", strip.w / 2f, 31f, paint)
        val lines = MlKitJapaneseOcrEngine().use {
            it.recognizeSubtitle(bitmap, strip, Box(132, 0, 1280, 720), pill = true) { true }.lines
        }
        assertTrue(lines.any { it.text.contains("重すぎた") && it.y in 628..650 &&
            it.x >= strip.x && it.x + it.width <= strip.right && it.height >= 12 })
    }

    @Test fun japaneseBitmap() {
        val bitmap = Bitmap.createBitmap(1440, 240, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(bitmap)
        canvas.drawColor(Color.WHITE)
        val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.BLACK
            textLocale = Locale.JAPANESE
            textSize = 86f
        }
        canvas.drawText("魔法少女の物語です。", 90f, 145f, paint)
        val lines = MlKitJapaneseOcrEngine().use { it.recognize(bitmap) }
        val actual = lines.joinToString("") { it.text }
        // Instrumentation stream only, for this synthetic test fixture.
        instrumentation.sendStatus(2, Bundle().apply { putString("stream", "MLKit fixture = " + actual + "\n") })
        assertTrue(actual, actual.contains("魔法少女"))
        assertTrue(lines.all { it.width > 0 && it.height > 0 })
        val mobile = OnnxMobileOcrEngine(context).use { it.recognize(bitmap) }
        assertTrue(mobile.toString(), mobile.any { it.text.contains("魔法少女") && it.confidence >= .52f })
    }

    @Test fun mainRestoresExpandedSettingsAndUnsavedOcrChoice() {
        fun find(view: View, prefix: String): TextView? {
            if (view is TextView && view.text.startsWith(prefix)) return view
            if (view is ViewGroup) for (index in 0 until view.childCount)
                find(view.getChildAt(index), prefix)?.let { return it }
            return null
        }
        fun MainActivity.control(prefix: String) = requireNotNull(find(window.decorView, prefix)) { prefix }
        ActivityScenario.launch(MainActivity::class.java).use { scenario ->
            scenario.onActivity {
                assertFalse(it.control("자동 추천으로 복원").isShown)
                it.control("⚙ 고급 설정").performClick()
                it.control(OcrChoice.MLKIT.title).performClick()
                assertTrue(it.control("문자 인식: 수동").text.contains("ML Kit"))
            }
            scenario.recreate()
            scenario.onActivity {
                assertTrue(it.control("문자 인식: 수동").text.contains("ML Kit"))
                val reset = it.control("자동 추천으로 복원")
                assertTrue(reset.isShown)
                reset.performClick()
                assertEquals(Settings(it).recommended.summary, it.control("문자 인식: 자동 추천").text.toString())
            }
        }
    }

    @Test fun mainAndDiagnostics() {
        ActivityScenario.launch(MainActivity::class.java).use { scenario ->
            scenario.onActivity { assertTrue(it.window.decorView.isShown) }
        }
        ActivityScenario.launch(DiagnosticActivity::class.java).use { scenario ->
            scenario.onActivity { assertTrue(it.window.decorView.isShown) }
        }
    }
}
