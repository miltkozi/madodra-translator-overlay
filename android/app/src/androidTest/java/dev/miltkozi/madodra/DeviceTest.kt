package dev.miltkozi.madodra

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.os.Bundle
import android.app.ForegroundServiceStartNotAllowedException
import com.google.android.gms.tasks.TaskCompletionSource
import java.util.concurrent.TimeoutException
import android.os.SystemClock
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
        configure(ui)
        assertEquals(0L, ingest(frame, 960, 540, 3840, 4).ticket)
        SystemClock.sleep(300)
        return ingest(frame, 960, 540, 3840, 4).ticket.also { assertTrue(it > 0) }
    }

    @Test fun bundledSelfTest() = MobileCore().use { core ->
        core.load(glossary)
        assertEquals(868, core.selfTest(glossary))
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
            core.configure(true, SafeArea(20, 10, 20, 10))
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
        assertEquals("/v2/usage", core.validate(Configuration(Provider.DEEPL, DEEPL_PRO)).probe)
        assertEquals("http://100.127.255.255:80", core.validate(Configuration(Provider.PLAMO, "http://100.127.255.255")).origin)
        for (bad in listOf(Configuration(Provider.PLAMO, "http://100.128.0.1"),
            Configuration(Provider.OPENAI, "http://openrouter.ai"),
            Configuration(Provider.AZURE, region = "bad\r\n"),
            Configuration(Provider.GOOGLE, "https://other.com"))) {
            assertThrows(IllegalArgumentException::class.java) { core.validate(bad) }
        }
    }

    @Test fun keystoreAuthenticatedBinding() {
        val store = KeyStoreSecretStore(context)
        val origin = "https://example.org:443"
        val data = store.encrypt(Provider.OPENAI, origin, "synthetic-test")
        assertEquals("synthetic-test", store.decrypt(Provider.OPENAI, origin, data))
        assertFalse(data.contentEquals(store.encrypt(Provider.OPENAI, origin, "synthetic-test")))
        assertThrows(AEADBadTagException::class.java) { store.decrypt(Provider.PLAMO, origin, data) }
        assertThrows(AEADBadTagException::class.java) { store.decrypt(Provider.OPENAI, "https://example.org:8443", data) }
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

    @Test fun damagedPreferencesAllowActivityRecovery() {
        val prefs = context.getSharedPreferences("translation", 0)
        val old = prefs.all
        val names = listOf("provider", "terms", "remote_plamo.url", "remote_plamo.model", "region")
        try {
            val edit = prefs.edit()
            names.forEach { edit.putBoolean(it, true) }
            assertTrue(edit.commit())
            val settings = Settings(context)
            assertEquals(Configuration(Provider.PLAMO), settings.configuration())
            assertEquals("", settings.overrides)
            assertTrue(settings.needsRepair)
            ActivityScenario.launch(MainActivity::class.java).use { scenario ->
                scenario.onActivity { assertTrue(it.window.decorView.isShown) }
            }
            settings.save(Configuration(Provider.PLAMO), "", "")
            assertFalse(Settings(context).apply { configuration(); overrides }.needsRepair)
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
        assertEquals(0.78f, params.alpha, 0f)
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
