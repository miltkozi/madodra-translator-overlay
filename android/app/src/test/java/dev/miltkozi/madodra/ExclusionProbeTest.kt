package dev.miltkozi.madodra

import org.junit.Assert.*
import org.junit.Test

class ExclusionProbeTest {
    private val excluded = ProbeResult(ProbeReason.OK)
    private val captured = ProbeResult(ProbeReason.CAPTURED, best = 64)
    private fun assertCaptured(result: ProbeResult) {
        assertEquals(ProbeReason.CAPTURED, result.reason)
        assertEquals(ExclusionState.FALLBACK_HYBRID, result.state)
        assertEquals(100, result.percent)
    }
    private val marker = Box(100, 100, 32, 32)

    @Test fun markerRequiresInteractiveUnlockedScreenAndUnclippedOpaqueView() {
        assertTrue(probeEnvironmentReady(true, false, true))
        assertFalse(probeEnvironmentReady(false, false, true))
        assertFalse(probeEnvironmentReady(true, true, true))
        assertFalse(probeEnvironmentReady(true, false, false))
        fun visible(attached: Boolean = true, shown: Boolean = true, alpha: Float = .99f,
                    w: Int = 2316, h: Int = 1080) =
            probeViewVisible(attached, shown, alpha, 2316, 1080, w, h)
        assertTrue(visible())
        assertFalse(visible(attached = false))
        assertFalse(visible(shown = false))
        assertFalse(visible(alpha = .98f))
        assertFalse(visible(w = 2315))
        assertFalse(visible(h = 1079))
    }

    private fun frame(box: Box, background: Int = 0x706080, visibleRows: Int = 8): Rgb = Rgb { x, y ->
        if (x !in box.x until box.right || y !in box.y until box.bottom) background
        else {
            val col = (x - box.x) * 8 / box.w
            val row = (y - box.y) * 8 / box.h
            val ink = if ((col + row) % 2 == 0) 0xff00ff else 0x00ffff
            fun mix(shift: Int) = (((ink ushr shift and 255) * 79 +
                (background ushr shift and 255) * 21) / 100) shl shift
            if (row >= visibleRows) background else mix(16) or mix(8) or mix(0)
        }
    }

    @Test fun committedCleanFrameHasNoMarker() {
        val actual = inspectMarker(marker, 640, 360) { x, y -> (x + y) % 200 * 0x010101 }
        assertEquals(ProbeReason.CLEAN, actual.reason)
        assertEquals(ExclusionState.FALLBACK_HYBRID, actual.state)
        val samples = ProbeFrames(6000)
        assertNull(samples.accept(actual, 100, 50_000_000))
        assertNull(samples.accept(actual, 163, 120_000_000))
        assertNull(samples.accept(actual, 170, 50_000_000))
        assertFalse(samples.taken)
        val confirmed = requireNotNull(samples.accept(actual, 180, 130_000_000))
        assertTrue(confirmed.report().contains("0%"))
        assertEquals(ExclusionState.VERIFIED_EXCLUDED, confirmed.state)
    }

    @Test fun delayedPresentationVetoesEarlyCleanFrame() {
        val clean = inspectMarker(marker, 640, 360) { _, _ -> 0x404040 }
        for (second in listOf(captured, ProbeResult(ProbeReason.PARTIAL_MARKER, 160, 2),
            ProbeResult(ProbeReason.MARKER_HIDDEN))) {
            val samples = ProbeFrames(6000)
            assertNull(samples.accept(clean, 200, 100_000_000))
            assertEquals(second, samples.accept(second, 220, 120_000_000))
            assertNull(samples.accept(clean, 400, 300_000_000))
        }
        val missing = ProbeFrames(6000)
        assertNull(missing.accept(clean, 200, 100_000_000))
        assertEquals(timeoutProbe, missing.accept(clean, 6000, 800_000_000))
    }

    @Test fun compositedMarkerIsCaughtAtEveryTwoPixelOffset() {
        for (x in -2..2) for (y in -2..2) for (background in listOf(0, 0xffffff, 0xa15bb2)) {
            val pixels = frame(marker.copy(x = marker.x + x, y = marker.y + y), background)
            assertCaptured(inspectMarker(marker, 640, 360, pixels))
        }
    }

    @Test fun centeredLetterboxScalePortraitAndCutout() {
        val safe = SafeArea(92, 0, 0, 0)
        val original = requireNotNull(markerBox(2316, 1080, safe))
        assertEquals(Box(1180, 516, 48, 48), original)
        val scaled = original.fit(2316, 1080, 1158, 648)
        assertEquals(Box(590, 312, 24, 24), scaled)
        assertCaptured(inspectMarker(scaled, 1158, 648, frame(scaled)))
        val small = original.fit(2316, 1080, 1544, 720)
        assertEquals(32, small.w)
        assertEquals(32, small.h)
        assertCaptured(inspectMarker(small, 1544, 720, frame(small)))
        val portrait = requireNotNull(markerBox(1080, 2316, SafeArea(0, 92, 0, 0)))
        assertEquals(Box(516, 1180, 48, 48), portrait)
        assertCaptured(inspectMarker(portrait, 1080, 2316, frame(portrait)))
        val edge = Box(2, 2, 32, 32)
        assertCaptured(inspectMarker(edge, 640, 360, frame(edge)))
    }

    @Test fun invalidGeometryBlackFramesAndAmbiguousCoverageFailClosed() {
        assertNull(markerBox(70, 70, SafeArea()))
        for (box in listOf(Box(-1, 0, 32, 32), Box(0, 10, 32, 32), Box(620, 100, 32, 32),
                Box(10, 10, 15, 15))) {
            val result = inspectMarker(box, 640, 360) { _, _ -> error("unexpected read") }
            assertEquals(if (box.w < 16) ProbeReason.SIZE else ProbeReason.BOUNDS, result.reason)
            assertTrue(result.inconclusive)
        }
        assertEquals(ProbeReason.DARK_FRAME, inspectMarker(marker, 640, 360) { _, _ -> 0 }.reason)
        val partial = inspectMarker(marker, 640, 360, frame(marker, visibleRows = 3))
        assertTrue(partial.inconclusive)
        assertEquals(ExclusionState.FALLBACK_HYBRID, partial.state)
        val dimPartial = inspectMarker(marker, 640, 360, frame(marker, background = 0, visibleRows = 1))
        assertEquals(ProbeReason.PARTIAL_MARKER, dimPartial.reason)
    }

    @Test fun loadingFrameAllowsTwoFreshCleanFramesBeforeDeadline() {
        val samples = ProbeFrames(6000)
        val black = inspectMarker(marker, 640, 360) { _, _ -> 0 }
        assertNull(samples.accept(black, 36, 0))
        assertFalse(samples.taken)
        val lit = inspectMarker(marker, 640, 360) { _, _ -> 0x303030 }
        assertNull(samples.accept(lit, 250, 250_000_000))
        assertEquals(ProbeReason.OK, samples.accept(lit, 314, 314_000_000)?.reason)
        assertTrue(samples.taken)
        assertNull(samples.timeoutOutcome())
    }

    @Test fun darkFrameBreaksCleanPairAndRestartsBothClocks() {
        val samples = ProbeFrames(6000)
        val clean = ProbeResult(ProbeReason.CLEAN, lit = 3)
        assertNull(samples.accept(clean, 100, 100_000_000))
        assertNull(samples.accept(ProbeResult(ProbeReason.DARK_FRAME), 180, 180_000_000))
        assertNull(samples.accept(clean, 300, 300_000_000))
        assertNull(samples.accept(clean, 364, 363_000_000))
        assertEquals(ProbeReason.OK, samples.accept(clean, 365, 365_000_000)?.reason)
    }

    @Test fun persistentDarkReportsLastSampleFromFrameOrTimer() {
        val dark = ProbeResult(ProbeReason.DARK_FRAME, lit = 2)
        for (timer in listOf(false, true)) {
            val samples = ProbeFrames(6000)
            assertNull(samples.accept(dark.copy(lit = 0), 50, 0))
            assertNull(samples.accept(dark, 5999, 5_999_000_000))
            val result = if (timer) samples.timeoutOutcome() else samples.accept(dark, 6000, 6_000_000_000)
            assertEquals(dark, result)
            assertEquals(ExclusionState.FALLBACK_HYBRID, result?.state)
            assertTrue(samples.taken)
            assertNull(samples.timeoutOutcome())
        }
        assertEquals(timeoutProbe, ProbeFrames(6000).timeoutOutcome())
    }

    @Test fun darkFrameCannotMaskMarkerOrOtherTerminalFailure() {
        for (reason in listOf(ProbeReason.CAPTURED, ProbeReason.PARTIAL_MARKER, ProbeReason.MARKER_HIDDEN,
            ProbeReason.SIZE, ProbeReason.BOUNDS, ProbeReason.ERROR, ProbeReason.OK)) {
            val samples = ProbeFrames(6000)
            assertNull(samples.accept(ProbeResult(ProbeReason.DARK_FRAME), 100, 0))
            val expected = if (reason == ProbeReason.OK) ProbeReason.ERROR else reason
            assertEquals(expected, samples.accept(ProbeResult(reason), 101, 1)?.reason)
            assertTrue(samples.taken)
            assertNull(samples.timeoutOutcome())
        }
    }

    @Test fun darkFramesCannotExtendDeadlineOrHideAStrongMarker() {
        val samples = ProbeFrames(6000)
        val dark = inspectMarker(marker, 640, 360) { _, _ -> 0 }
        assertEquals(timeoutProbe, samples.accept(dark, 6000, 0))
        assertNull(samples.accept(excluded, 6001, 1))
        val capturedOnBlack = inspectMarker(marker, 640, 360, frame(marker, background = 0))
        assertTrue(capturedOnBlack.lit < 3)
        assertCaptured(capturedOnBlack)
        assertEquals(capturedOnBlack, ProbeFrames(6000).accept(capturedOnBlack, 36, 0))
    }

    @Test fun darkCharcoalModalAndLetterboxesAreNotBlackTransitions() {
        val point = requireNotNull(markerBox(2316, 1080, SafeArea(94, 0, 0, 0)))
        val modal = inspectMarker(point, 2316, 1080) { x, y ->
            if (x in 460..1855 && y in 122..958) 0x1c1a1e else 0
        }
        assertTrue(modal.lit >= 100)
        assertEquals(ProbeReason.CLEAN, modal.reason)
        val black = inspectMarker(point, 2316, 1080) { _, _ -> 0xff000000.toInt() }
        assertEquals(0, black.lit)
        assertEquals(ProbeReason.DARK_FRAME, black.reason)
        for (count in 2..4) {
            var samples = 0
            val dim = inspectMarker(point, 2316, 1080) { x, _ ->
                if (x < 600 && samples++ < count) 0x000008 else 0x070707
            }
            assertEquals(count, dim.lit)
            assertEquals(count >= 3, dim.reason == ProbeReason.CLEAN)
        }
    }

    @Test fun balancedStrayMatchesAndPartialMarkerThresholds() {
        for (cells in listOf(2, 4, 6, 8, 10, 34, 36, 64)) {
            val result = inspectMarker(marker, 640, 360) { x, y ->
                val dx = x - marker.x
                val dy = y - marker.y
                if (dx in 0..31 && dy in 0..31 && dx % 4 == 2 && dy % 4 == 2 &&
                    dy / 4 * 8 + dx / 4 < cells) markerColor(dx / 4, dy / 4) else 0x404040
            }
            assertEquals(cells, result.best)
            assertEquals(160, result.lit)
            assertEquals(when {
                cells < 36 -> ProbeReason.PARTIAL_MARKER
                else -> ProbeReason.CAPTURED
            }, result.reason)
            assertEquals(ExclusionState.FALLBACK_HYBRID, result.state)
            assertEquals(cells in 1..35, result.inconclusive)
            assertEquals(result, ProbeFrames(6000).accept(result, 100, 0))
        }
    }

    @Test fun shiftedLayerUsesLocalClipThenScreenOriginBeforeScaling() {
        val local = Box(1087, 509, 48, 48)
        val clip = Box(0, 0, 2222, 1073)
        val actual = requireNotNull(local.markerOnScreen(clip, 94, 7, 2316, 1080))
        assertEquals(markerBox(2316, 1080, SafeArea(94, 0, 0, 0)), actual)
        val projected = actual.fit(2316, 1080, 1158, 648)
        assertEquals(Box(591, 312, 24, 24), projected)
        assertCaptured(inspectMarker(projected, 1158, 648, frame(projected)))
        assertNull(local.markerOnScreen(clip.copy(w = 1110), 94, 7, 2316, 1080))
        assertNull(local.markerOnScreen(clip, -1200, 7, 2316, 1080))
    }

    @Test fun diagnosticSummaryContainsOnlyAllowedFields() {
        val partial = ProbeResult(ProbeReason.PARTIAL_MARKER, lit = 50, best = 10)
        assertEquals("state=FALLBACK_HYBRID reason=partial percent=16 w=640 h=360 sw=2316 sh=1080 lit=50 best=10",
            partial.summary(640, 360, 2316, 1080))
        for (reason in ProbeReason.entries) assertTrue(ProbeResult(reason).report().endsWith(reason.code))
    }

    @Test fun unsupportedOrOptedOutSessionsNeverProbe() {
        for (api in listOf(31, 32, 33, 34, 37)) {
            val state = CaptureState()
            state.beginSession(api, requested = api < 34)
            state.resize(2316, 1080)
            state.finishProbe(excluded)
            state.choose(Mode.AUTO)
            assertEquals(ExclusionState.FALLBACK_HYBRID, state.exclusion)
            assertFalse(state.live)
            assertEquals(Mode.STORY, state.active)
        }
    }

    @Test fun userChoiceDoesNotAuthorizeLiveUntilProbePasses() {
        val state = CaptureState()
        state.beginSession(34, true)
        assertEquals(ExclusionState.PROBING, state.exclusion)
        assertFalse(state.live)
        state.choose(Mode.AUTO)
        assertEquals(Mode.STORY, state.active)
        state.finishProbe(excluded)
        assertTrue(state.live)
        assertEquals(Mode.AUTO, state.active)
        assertEquals(ActiveChip.AUTO, state.active.chip)
        state.revoke(state.proofEpoch)
        assertEquals(Mode.STORY, state.active)
        state.finishProbe(excluded)
        assertFalse(state.live)
    }

    @Test fun switchingPillModesPreservesProofAndExplicitStoryChoice() {
        val state = CaptureState()
        state.beginSession(37, true, 2316, 1080)
        state.finishProbe(excluded)
        assertEquals(Mode.AUTO, state.active)
        for (mode in listOf(Mode.STORY, Mode.AUTO, Mode.SCAN_PENDING, Mode.AUTO, Mode.STORY)) {
            state.choose(mode)
            assertEquals(mode, state.active)
            assertEquals(ExclusionState.VERIFIED_EXCLUDED, state.exclusion)
            assertFalse(state.resize(2316, 1080))
            assertFalse(state.visibilityChanged(true))
        }
        state.resize(1080, 2316)
        assertEquals(ExclusionState.PROBING, state.exclusion)
        state.finishProbe(excluded)
        assertEquals(Mode.STORY, state.active)
        state.choose(Mode.AUTO)
        state.revoke(state.proofEpoch)
        assertEquals(Mode.STORY, state.active)
        assertEquals(ExclusionState.FALLBACK_HYBRID, state.exclusion)
    }

    @Test fun resizeAndVisibilityRequireFreshProofBeforeResuming() {
        val state = CaptureState()
        state.beginSession(37, true)
        state.finishProbe(excluded)
        state.choose(Mode.AUTO)
        state.resize(2316, 1080)
        assertEquals(ExclusionState.PROBING, state.exclusion)
        assertFalse(state.live)
        state.finishProbe(excluded)
        assertEquals(Mode.AUTO, state.active)
        state.visibilityChanged(false)
        state.finishProbe(excluded)
        assertEquals(Mode.HIDDEN, state.active)
        assertFalse(state.live)
        state.visibilityChanged(true)
        assertEquals(ExclusionState.PROBING, state.exclusion)
        state.finishProbe(captured)
        assertEquals(Mode.STORY, state.active)
        state.choose(Mode.AUTO)
        assertEquals(Mode.STORY, state.active)
        assertFalse(state.live)
    }

    @Test fun autoCadenceThrottlesAndManualScansStillNeedBlankCommits() {
        assertTrue(LiveCadence(Mode.AUTO).delay(0, 0) in 250L..400L)
        assertTrue(LiveCadence(Mode.AUTO).delay(3, 0) > LiveCadence(Mode.AUTO).delay(0, 0))
        val state = CaptureState()
        state.beginSession(37, true)
        state.finishProbe(excluded)
        state.choose(Mode.SCAN_PENDING)
        val guard = OverlayExclusion(state.active, true)
        assertTrue(guard.needsBlank)
        assertFalse(guard.takeFrame())
        state.published()
        state.resize(1080, 2316)
        assertEquals(Mode.STORY, state.mode)
        assertFalse(state.live)
    }
}
