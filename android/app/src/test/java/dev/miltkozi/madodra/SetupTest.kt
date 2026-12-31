package dev.miltkozi.madodra

import org.junit.Assert.*
import org.junit.Test
import java.io.File
import java.nio.channels.FileChannel

class SetupTest {
    private val fast = OcrSelection(OcrChoice.ONNX_V6_SMALL, OcrAccelerator.NPU, true)
    private val portable = OcrSelection(OcrChoice.ONNX_HYBRID_5S, OcrAccelerator.CPU, true)

    @Test fun recommendationUsesBothSocAndPackagedBackend() {
        assertEquals(fast, defaultOcrSelection("Qualcomm", "qcom", "kalama", true))
        assertEquals(fast, defaultOcrSelection("unknown", "qcom", "sm8550", true))
        assertEquals(portable, defaultOcrSelection("Qualcomm", "qcom", "kalama", false))
        for ((vendor, hardware) in listOf("Samsung" to "exynos", "MediaTek" to "mt6893",
            "Google" to "tensor", "unknown" to "WsaNext", "unknown" to "ranchu")) {
            assertEquals(portable, defaultOcrSelection(vendor, hardware, "unknown", true))
        }
    }

    @Test fun automaticOnlyWhenBothOverridesAreAbsent() {
        val prefs = mutableMapOf("provider" to Provider.GOOGLE.key)
        for (recommended in listOf(fast, portable)) {
            val reader = PreferenceReader(recommended) { prefs }
            assertEquals(recommended, reader.selection)
            prefs[OcrChoice.PREFERENCE] = OcrChoice.MLKIT.key
            assertEquals(OcrSelection(OcrChoice.MLKIT, OcrAccelerator.CPU, false), reader.selection)
            prefs[OcrAccelerator.PREFERENCE] = OcrAccelerator.GPU.key
            assertEquals(OcrSelection(OcrChoice.MLKIT, OcrAccelerator.GPU, false), reader.selection)
            prefs.remove(OcrChoice.PREFERENCE)
            assertEquals(OcrSelection(OcrChoice.ONNX_V6_SMALL, OcrAccelerator.GPU, false), reader.selection)
            prefs.remove(OcrAccelerator.PREFERENCE)
            assertEquals(recommended, reader.selection)
        }
    }

    @Test fun unavailableHtpOpensHybridOnlyForAutomaticSelection() {
        val assets = File("src/main/assets")
        val labels = assets.resolve(fast.engine.asset("dict.txt")).readLines()
        for (automatic in listOf(true, false)) {
            val selected = fast.copy(automatic = automatic)
            val expected = if (automatic) OcrChoice.ONNX_HYBRID_5S else OcrChoice.ONNX_V6_SMALL
            val stats = OcrStats().apply { beginOpen(selected.engine, selected.accelerator) }
            val opened = mutableListOf<String>()
            var notices = 0
            // A host JVM cannot configure Android QNN. Exercise the real session
            // recovery, including the asset actually mapped by the CPU detector.
            MobilePaddleOcr(labels, selected.accelerator, stats, { notices++ }, choice = selected.engine,
                cpuEngine = selected.cpuEngine) { asset ->
                opened += asset
                assets.resolve(asset).inputStream().channel.use { it.map(FileChannel.MapMode.READ_ONLY, 0, it.size()) }
            }.use { model ->
                assertTrue(model.recognize(IntArray(320 * 192), 320, 192).isEmpty())
                assertEquals(setOf(expected.asset("det.onnx"), expected.asset("rec.onnx")), opened.toSet())
                assertEquals(expected, stats.model)
                assertEquals(OcrAccelerator.CPU, stats.resolved)
                assertNotNull(stats.fallbackReason)
                assertEquals(1, notices)
            }
        }
    }

    @Test fun permissionsCollapseAfterBothGrantsButOnlyOverlayBlocksStart() {
        assertTrue(permissionState(32, true, false).complete)
        assertFalse(permissionState(32, false, true).complete)
        assertFalse(permissionState(33, true, false).complete)
        assertFalse(permissionState(35, false, true).complete)
        assertTrue(permissionState(35, true, true).complete)
        assertTrue(permissionState(33, true, false).canStart)
        assertFalse(permissionState(35, false, true).canStart)
        assertFalse(permissionState(33, false, false).canStart)
    }

    @Test fun permissionRefreshOnlyReplacesResolvedPermissionPrompts() {
        val overlayOnly = permissionState(35, true, false)
        assertEquals(OVERLAY_READY, overlayOnly.updatedGuide(OVERLAY_GUIDE))
        assertNull(overlayOnly.updatedGuide(NOTIFICATION_GUIDE))
        assertNull(permissionState(35, false, true).updatedGuide(OVERLAY_GUIDE))
        val both = permissionState(35, true, true)
        for (prompt in listOf(OVERLAY_GUIDE, OVERLAY_SETTINGS_ERROR, NOTIFICATION_GUIDE,
            NOTIFICATION_SETTINGS_ERROR, OVERLAY_READY)) {
            assertEquals("1단계 · 권한 준비 완료", both.updatedGuide(prompt))
        }
        for (message in listOf("화면 공유 중지됨", "연결 성공", "FAIL · 인증 키 오류", "화면 공유 권한을 확인하고 다시 시도하세요.")) {
            assertNull(both.updatedGuide(message))
        }
    }

    @Test fun deepLRotationUsesSwitchInBothDirectionsAndKeepsEditorOpen() {
        val free = Provider.DEEPL.defaultUrl
        for (pro in listOf(true, false)) {
            val old = if (pro) free else DEEPL_PRO
            val effective = serverAddress(Provider.DEEPL, old, pro)
            assertEquals(if (pro) DEEPL_PRO else free, effective)
            val restored = serverAddress(Provider.DEEPL, effective, pro)
            assertEquals(effective, restored)
            assertEquals(pro, restored == DEEPL_PRO)
            val status = ServerState(restored == old, true, StoredKey.VALID)
            assertFalse(status.collapsed(false))
            assertFalse(status.copy(configured = true).collapsed(true))
            assertTrue(status.copy(configured = true).collapsed(false))
        }
        assertEquals("https://example.org", serverAddress(Provider.OPENAI, " https://example.org ", true))
    }

    @Test fun saveOrProbeCompletionPreservesQueuedStartExactlyOnce() {
        val checks = ServerChecks()
        val config = Configuration(Provider.DEEPL)
        val start = checks.request(config, begin = true)
        val afterProbe = checks.request(config.copy())
        assertFalse(checks.accept(start, config, ready = true))
        assertTrue(checks.accept(afterProbe, config, ready = true))
        assertTrue(afterProbe.begin)
        assertFalse(checks.accept(afterProbe, config, ready = true))
        assertTrue(checks.finishStart(afterProbe, config))
        assertFalse(checks.finishStart(afterProbe, config))
        assertFalse(checks.request(config).begin)
    }

    @Test fun pendingStartCannotMoveToAnotherDraftOrSurviveCancellation() {
        val checks = ServerChecks()
        val free = Configuration(Provider.DEEPL)
        val pro = free.copy(url = DEEPL_PRO)
        val start = checks.request(free, begin = true)
        val changed = checks.request(pro)
        assertFalse(changed.begin)
        assertFalse(checks.accept(start, free, ready = true))
        assertFalse(checks.accept(changed, free, ready = true))
        val cancelled = checks.request(free, begin = true)
        checks.invalidate()
        assertFalse(checks.accept(cancelled, free, ready = true))
        assertFalse(checks.request(free).begin)
    }

    @Test fun stopOrEditDuringSaveBlocksCaptureEvenIfDraftIsRestored() {
        val checks = ServerChecks()
        val config = Configuration(Provider.DEEPL)
        val start = checks.request(config, begin = true)
        assertTrue(checks.accept(start, config, ready = true))
        assertTrue(checks.hasStart)
        checks.invalidate()
        assertFalse(checks.hasStart)
        assertFalse(checks.finishStart(start, config))

        val edited = checks.request(config, begin = true)
        assertTrue(checks.accept(edited, config, ready = true))
        assertFalse(checks.finishStart(edited, config.copy(url = DEEPL_PRO)))
        assertFalse(checks.finishStart(edited, config))
    }

    @Test fun lateSaveCannotLaunchOrConsumeNewerStartForSameServer() {
        val checks = ServerChecks()
        val config = Configuration(Provider.GOOGLE)
        val old = checks.request(config, begin = true)
        assertTrue(checks.accept(old, config, ready = true))
        val newer = checks.request(config, begin = true)
        assertTrue(checks.accept(newer, config, ready = true))
        assertFalse(checks.finishStart(old, config))
        assertTrue(checks.finishStart(newer, config))
        val blocked = checks.request(config, begin = true)
        assertTrue(checks.accept(blocked, config, ready = false))
        assertFalse(checks.finishStart(blocked, config))
    }

    @Test fun serverRequiresSavedConfigurationAndAnyRequiredKey() {
        assertFalse(ServerState().collapsed(false))
        assertFalse(ServerState(false, true, StoredKey.VALID).collapsed(false))
        assertFalse(ServerState(true, true, StoredKey.MISSING).collapsed(false))
        for (ready in listOf(ServerState(true, false), ServerState(true, true, StoredKey.VALID))) {
            assertTrue(ready.collapsed(false))
            assertFalse(ready.collapsed(true))
        }
    }

    @Test fun unreadableKeysStayDeletableAndBlockRequiredAndOptionalServers() {
        assertEquals(StoredKey.MISSING, storedKeyStatus { "" })
        assertEquals(StoredKey.VALID, storedKeyStatus { "fixture" })
        assertEquals(StoredKey.DAMAGED, storedKeyStatus { " " })
        for (failure in listOf(javax.crypto.AEADBadTagException(), IllegalArgumentException(),
            java.security.KeyStoreException(), TranslationError(Failure.Auth))) {
            val key = storedKeyStatus { throw failure }
            assertEquals(StoredKey.DAMAGED, key)
            for (required in listOf(true, false)) {
                val state = ServerState(true, required, key)
                assertTrue(state.hasKey)
                assertFalse(state.ready)
                assertFalse(state.collapsed(false))
                assertTrue(state.copy(key = StoredKey.VALID).ready)
                val deleted = state.copy(key = StoredKey.MISSING)
                assertFalse(deleted.hasKey)
                assertEquals(!required, deleted.ready)
            }
        }
    }

    @Test fun rotationKeepsManualDraftAndAutomaticResetSeparateFromPersistedChoice() {
        val manual = fast.copy(automatic = false)
        assertEquals(manual, restoreSelection(manual, portable, null, null, null))
        assertEquals(manual, restoreSelection(portable, fast, false, "onnx_v6_small", "npu"))
        assertEquals(portable, restoreSelection(manual, portable, true, "onnx_v6_small", "npu"))
        assertTrue(manual.summary.contains("수동"))
        assertTrue(fast.summary.contains("스냅드래곤 NPU"))
        assertTrue(portable.summary.contains("Hybrid 5S · CPU"))
        assertTrue(liveSwitchChecked(34, null))
        assertFalse(liveSwitchChecked(34, false))
        assertFalse(liveSwitchChecked(33, true))
    }

    @Test fun leavingActivityCancelsQueuedSaveAndLateConsent() {
        val checks = ServerChecks()
        val config = Configuration(Provider.PLAMO)
        val start = checks.request(config, begin = true)
        assertTrue(checks.accept(start, config, ready = true))
        assertTrue(checks.stillSaving(start))
        checks.invalidate()
        assertFalse(checks.stillSaving(start))
        assertFalse(checks.finishStart(start, config))
        assertFalse(checks.request(config).begin)
    }

    @Test fun rotationRetainsModelDraftsUpToTheJniByteLimit() {
        for (value in listOf("x".repeat(2049), "x".repeat(4096), "가".repeat(1365) + "x", "😀".repeat(1024))) {
            assertEquals(value, modelDraft(value))
            assertNull(modelDraft(value.padEnd(4097, 'x')))
        }
        assertNull(modelDraft("가".repeat(1366)))
        assertNull(modelDraft("😀".repeat(1024) + "a"))
        assertNull(modelDraft("\ud800"))
    }
}
