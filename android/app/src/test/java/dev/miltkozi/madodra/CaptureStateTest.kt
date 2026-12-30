package dev.miltkozi.madodra

import org.junit.Assert.*
import org.junit.Test

class CaptureStateTest {
    @Test fun busyBitmapSlotRejectsOnlyTheIncomingTicket() {
        val id = CaptureGeneration()
        val slot = java.util.concurrent.Semaphore(1)
        var copies = 0
        fun offer(ticket: Long) = slot.handoffTicket(id, ticket,
            { ++copies }, { fail() }) { assertTrue(id.valid(ticket)) }
        assertTrue(offer(275))
        assertFalse(offer(276))
        assertTrue(id.valid(275))
        assertEquals(0, slot.availablePermits())
        assertEquals(1, copies)
        id.select(0) // A real clear still retires the worker.
        assertFalse(offer(277))
        assertEquals(0L, id.current)
        slot.release()
        assertTrue(offer(278))
        assertTrue(id.valid(278))
    }

    @Test fun offscreenTapsPreserveAutoUntilFreshProbeSucceeds() {
        val state = CaptureState()
        state.beginSession(37, true, 2316, 1080)
        state.finishProbe(ProbeResult(ProbeReason.OK))
        assertEquals(Mode.AUTO, state.active)
        assertTrue(state.visibilityChanged(false))
        assertEquals(Mode.HIDDEN, state.active)
        for (tap in listOf(Mode.STORY, scanTap())) {
            assertEquals("공유 중인 앱이 화면에 없습니다", state.onModeTap(tap) { fail() })
            assertEquals(Mode.AUTO, state.mode)
        }
        assertTrue(state.visibilityChanged(true))
        assertEquals(ExclusionState.PROBING, state.exclusion)
        assertFalse(state.live)
        state.finishProbe(ProbeResult(ProbeReason.OK))
        assertEquals(Mode.AUTO, state.active)
        assertTrue(state.live)
        var changes = 0
        assertEquals("스토리 자동 번역 대기 중", state.onModeTap(Mode.STORY) { changes++ })
        assertEquals(Mode.STORY, state.active)
        assertNull(state.onModeTap(scanTap()) { changes++ })
        assertEquals(Mode.SCAN_PENDING, state.active)
        assertEquals(2, changes)
    }

    @Test fun parkingMatchesCaptureSizeAndRebindsBeforeClosingOldSink() {
        val events = mutableListOf<String>()
        class Reader(val name: String) : AutoCloseable {
            override fun close() { events.add("close $name") }
        }
        val outputs = ProjectionOutputs(
            { w, h -> Reader("${w}x$h") }, { events.add("bind ${it?.name}") }, { events.add("release") })
        outputs.ensureParked(1544, 720) { events.add("create ${it.name}") }
        outputs.attach(Reader("probe"))
        outputs.detach()
        assertNull(outputs.reader)
        outputs.detach()
        outputs.ensureParked(1544, 720) { fail() }
        outputs.ensureParked(720, 1544) { fail() }
        outputs.attach(Reader("rotated"))
        outputs.detach()
        outputs.attach(Reader("resumed"))
        outputs.closeDisplay()
        assertNull(outputs.reader)
        assertEquals(listOf("create 1544x720", "bind probe", "bind 1544x720", "close probe",
            "bind 720x1544", "close 1544x720", "bind rotated", "bind 720x1544", "close rotated",
            "bind resumed", "bind null", "release", "close resumed", "close 720x1544"), events)
    }

    @Test fun parkedFramesAreClosedEvenWhenCallbacksOutliveTheReader() {
        var closed = 0
        repeat(3) { drainParkedFrame { AutoCloseable { closed++ } } }
        drainParkedFrame { null }
        drainParkedFrame { error("reader closed") }
        drainParkedFrame { AutoCloseable { error("image already closed") } }
        assertEquals(3, closed)
    }

    @Test fun failedParkingSwapKeepsPreviousSinkUntilRelease() {
        val closed = mutableListOf<Int>()
        val outputs = ProjectionOutputs({ w, _ -> AutoCloseable { closed.add(w) } },
            { error("revoked") }, { error("already released") })
        outputs.ensureParked(1544, 720) {}
        assertThrows(IllegalStateException::class.java) { outputs.ensureParked(720, 1544) { fail() } }
        assertEquals(listOf(720), closed)
        outputs.ensureParked(1544, 720) { fail() }
        outputs.closeDisplay()
        assertEquals(listOf(720, 1544), closed)
    }

    @Test fun failedSurfaceOperationsStillReleaseReadersAndDisplay() {
        var closed = 0
        var released = false
        val outputs = ProjectionOutputs({ _, _ -> AutoCloseable { closed++ } }, { error("revoked") }, { released = true })
        assertThrows(IllegalStateException::class.java) { outputs.ensureParked(640, 360) { error("creation") } }
        assertEquals(1, closed)
        outputs.ensureParked(640, 360) {}
        assertThrows(IllegalStateException::class.java) { outputs.attach(AutoCloseable { closed++ }) }
        assertNull(outputs.reader)
        outputs.closeDisplay()
        assertTrue(released)
        assertEquals(3, closed)
    }

    @Test fun revokedLiveLayerMustCommitBothClearsBeforeHybridCapture() {
        val state = CaptureState()
        state.beginSession(35, true, 2316, 1080)
        state.finishProbe(ProbeResult(ProbeReason.OK))
        assertFalse(state.captureBarrier(false).needsBlank)
        assertTrue(state.revoke(state.proofEpoch))
        val interrupted = state.captureBarrier(false)
        assertTrue(interrupted.needsBlank)
        assertFalse(interrupted.committed(true))
        state.choose(Mode.HIDDEN)
        state.choose(Mode.STORY)
        val hybrid = state.captureBarrier(false)
        assertTrue(hybrid.needsBlank)
        assertFalse(hybrid.takeFrame())
        assertFalse(hybrid.committed(false))
        assertFalse(hybrid.takeFrame())
        assertTrue(hybrid.committed(true))
        assertTrue(hybrid.takeFrame())
        assertFalse(hybrid.inPlace)
        state.blankCommitted()
        assertFalse(state.captureBarrier(false).needsBlank)
    }

    @Test fun queuedLeakSurvivesModeChangesButCannotRevokeAnotherProof() {
        val state = CaptureState()
        state.beginSession(35, true, 2316, 1080)
        state.beginProbe(0)
        val epoch = state.proofEpoch
        state.finishProbe(ProbeResult(ProbeReason.OK))
        state.choose(Mode.STORY)
        state.choose(Mode.AUTO)
        assertTrue(state.revoke(epoch))
        assertFalse(state.live)
        assertEquals(Mode.STORY, state.active)
        state.resize(1920, 1080)
        state.beginProbe(10)
        state.finishProbe(ProbeResult(ProbeReason.OK))
        assertFalse(state.revoke(epoch))
        assertTrue(state.live)
    }

    @Test fun halfTurnRetiresFrozenScanAndProofEvenOnUnchangedDimensions() {
        for (api in listOf(31, 35)) {
            val state = CaptureState()
            state.beginSession(api, true, 2316, 1080, 1)
            state.finishProbe(ProbeResult(ProbeReason.OK))
            val epoch = state.proofEpoch
            state.choose(Mode.SCAN_PENDING)
            state.published()
            assertFalse(state.configurationChanged(2316, 1080, 1))
            assertTrue(state.configurationChanged(2316, 1080, 3))
            assertTrue(state.proofEpoch > epoch)
            assertFalse(state.live)
            assertEquals(Mode.STORY, state.active)
            assertFalse(state.configurationChanged(2316, 1080, 3))
        }
    }

    @Test fun failedDisplayCreationConsumesConsent() {
        for (throws in listOf(false, true)) {
            val consent = DisplayCreation()
            var calls = 0
            repeat(2) {
                assertThrows(RuntimeException::class.java) {
                    consent.create<Any> { calls++; if (throws) error("failure") else null }
                }
            }
            assertEquals(1, calls)
        }
    }

    @Test fun liveSwitchRestoresTheUsersChoiceIndependentlyOfPendingConsent() {
        assertTrue(liveSwitchChecked(35, null))
        assertTrue(liveSwitchChecked(35, true))
        assertFalse(liveSwitchChecked(35, false))
        assertFalse(liveSwitchChecked(33, true))
    }

    @Test fun failedBitmapCreationAndRejectedSubmissionReleaseExactlyOnce() {
        val slot = java.util.concurrent.Semaphore(1)
        var recycled = 0
        assertThrows(IllegalStateException::class.java) {
            slot.handoff<Any>({ error("copy failed") }, { recycled++ }, { fail() })
        }
        assertEquals(1, slot.availablePermits())
        assertEquals(0, recycled)
        assertThrows(java.util.concurrent.RejectedExecutionException::class.java) {
            slot.handoff({ Any() }, { recycled++ }, { throw java.util.concurrent.RejectedExecutionException() })
        }
        assertEquals(1, slot.availablePermits())
        assertEquals(1, recycled)
        assertTrue(slot.handoff({ Any() }, { fail() }, {}))
        assertEquals(0, slot.availablePermits())
    }

    @Test fun frozenScanCannotRepeatOnResizeOrVisibility() {
        for (visible in listOf(true, false)) {
            val state = CaptureState()
            state.choose(Mode.SCAN_PENDING)
            state.published()
            assertEquals(Mode.SCAN_FROZEN, state.active)
            if (visible) state.resize(2316, 1080) else state.visibilityChanged(false)
            assertEquals(if (visible) Mode.STORY else Mode.HIDDEN, state.active)
            state.visibilityChanged(true)
            assertEquals(Mode.STORY, state.active)
            state.published()
            assertEquals(Mode.STORY, state.active)
        }
    }

    @Test fun pendingScanBelongsToTheTappedDisplay() {
        val state = CaptureState()
        state.choose(Mode.SCAN_PENDING)
        state.visibilityChanged(false)
        state.choose(Mode.SCAN_PENDING)
        state.visibilityChanged(true)
        assertEquals(Mode.STORY, state.active)
        state.choose(Mode.SCAN_PENDING)
        assertEquals(Mode.SCAN_PENDING, state.active)
        state.resize(1080, 2316)
        assertEquals(Mode.STORY, state.active)
        assertThrows(IllegalArgumentException::class.java) { state.choose(Mode.SCAN_FROZEN) }
    }

    @Test fun oneUiSurfaceEchoesDoNotRestartProbeOrLiveCapture() {
        val state = CaptureState()
        state.beginSession(37, true, 2316, 1080)
        val proof = ProbeResult(ProbeReason.OK)
        var generation = CaptureGeneration()
        var restarts = 0
        fun event(changed: Boolean) {
            if (changed) {
                generation.invalidate()
                generation = CaptureGeneration()
                restarts++
            }
        }
        fun echo() {
            repeat(100) {
                event(state.resize(2316, 1080))
                event(state.visibilityChanged(true))
                event(state.configurationChanged(2316, 1080))
            }
        }
        val probe = generation
        echo()
        assertTrue(probe.active)
        assertEquals(ExclusionState.PROBING, state.exclusion)
        state.finishProbe(proof)
        state.choose(Mode.AUTO)
        generation.select(42)
        echo()
        assertTrue(probe.valid(42))
        assertEquals(Mode.AUTO, state.active)
        assertEquals(0, restarts)

        event(state.resize(1920, 1080))
        assertFalse(probe.active)
        assertEquals(1, restarts)
        assertEquals(ExclusionState.PROBING, state.exclusion)
        event(state.resize(1920, 1080))
        event(state.configurationChanged(2316, 1080))
        assertEquals(1, restarts)
        assertEquals(1920, state.width)
        state.finishProbe(proof)
        event(state.visibilityChanged(false))
        event(state.visibilityChanged(false))
        assertEquals(2, restarts)
        assertEquals(Mode.HIDDEN, state.active)
        assertFalse(state.live)
        event(state.visibilityChanged(true))
        event(state.visibilityChanged(true))
        assertEquals(3, restarts)
        assertEquals(ExclusionState.PROBING, state.exclusion)
        state.finishProbe(proof)
        assertEquals(Mode.AUTO, state.active)
    }

    @Test fun landscapeTaskWaitsForPortraitWindowToRotateBeforeLiveProbe() {
        val state = CaptureState()
        state.beginSession(37, true, 1080, 2316)
        val initial = state.beginProbe(0)
        assertEquals(ProbeStep.WAIT, initial.sample(0, 1080, 2316, state.width, state.height))
        assertTrue(state.resize(2316, 1080))
        val taskFirst = state.beginProbe(50)
        for (now in 50L..2000L step PROBE_POLL_MS) {
            assertEquals(ProbeStep.WAIT, taskFirst.sample(now, 1080, 2316, state.width, state.height))
            assertFalse(state.resize(2316, 1080))
            assertFalse(state.configurationChanged(1080, 2316))
            assertEquals(ExclusionState.PROBING, state.exclusion)
            assertFalse(state.live)
        }
        // The task already has the target size. The physical window still changed.
        assertTrue(state.configurationChanged(2316, 1080))
        assertFalse(state.configurationChanged(2316, 1080))
        val rotated = state.beginProbe(2100)
        assertEquals(initial.deadline, rotated.deadline)
        assertEquals(ProbeStep.WAIT, rotated.sample(2100, 2316, 1080, state.width, state.height))
        assertEquals(ProbeStep.READY, rotated.sample(2250, 2316, 1080, state.width, state.height))
        assertFalse(state.live)
        state.finishProbe(ProbeResult(ProbeReason.OK))
        state.choose(Mode.AUTO)
        assertEquals(Mode.AUTO, state.active)
    }

    @Test fun resizeCarriesDarkDiagnosticButNotCleanSamplesToSharedDeadline() {
        val state = CaptureState()
        state.beginSession(37, true, 2316, 1080)
        val first = state.beginProbe(0)
        val dark = ProbeResult(ProbeReason.DARK_FRAME, lit = 2)
        val clean = ProbeResult(ProbeReason.CLEAN, lit = 160)
        assertNull(first.samples.accept(dark, 5700, 5_700_000_000))
        assertNull(first.samples.accept(clean, 5800, 5_800_000_000))
        assertTrue(state.resize(1080, 2316))
        val resized = state.beginProbe(5900)
        assertEquals(6000L, resized.deadline)
        assertNull(resized.samples.accept(clean, 5999, 5_999_000_000))
        assertEquals(ProbeStep.TIMEOUT, resized.sample(6000, 1080, 2316, 1080, 2316))
        val outcome = requireNotNull(resized.samples.timeoutOutcome())
        assertEquals(dark, outcome)
        state.finishProbe(outcome)
        assertEquals(ExclusionState.FALLBACK_HYBRID, state.exclusion)
        assertTrue(state.resize(2316, 1080))
        val fresh = state.beginProbe(6100)
        assertEquals(12100L, fresh.deadline)
        assertEquals(timeoutProbe, fresh.samples.timeoutOutcome())
    }

    @Test fun visibilityLossAndNewSessionClearPendingDarkEvidence() {
        for (newSession in listOf(false, true)) {
            val state = CaptureState()
            state.beginSession(37, true)
            assertNull(state.beginProbe(0).samples.accept(ProbeResult(ProbeReason.DARK_FRAME), 100, 0))
            if (newSession) state.beginSession(37, true) else {
                assertTrue(state.visibilityChanged(false))
                assertTrue(state.visibilityChanged(true))
            }
            val fresh = state.beginProbe(200)
            assertEquals(6200L, fresh.deadline)
            assertEquals(timeoutProbe, fresh.samples.timeoutOutcome())
        }
    }

    @Test fun unsettledOrientationAndMissingFrameShareOneBoundedDeadline() {
        for (aligned in listOf(false, true)) {
            val state = CaptureState()
            state.beginSession(37, true, 1080, 2316)
            val initial = state.beginProbe(100)
            // Window-first ordering, with no task resize until near the deadline.
            assertTrue(state.configurationChanged(2316, 1080))
            val waiting = state.beginProbe(4000)
            assertEquals(ProbeStep.WAIT, waiting.sample(4000, 2316, 1080, state.width, state.height))
            if (aligned) assertTrue(state.resize(2316, 1080))
            val probe = state.beginProbe(5000)
            assertEquals(6100L, initial.deadline)
            assertEquals(initial.deadline, probe.deadline)
            probe.sample(5000, 2316, 1080, state.width, state.height)
            assertEquals(if (aligned) ProbeStep.READY else ProbeStep.WAIT,
                probe.sample(6099, 2316, 1080, state.width, state.height))
            assertEquals(ProbeStep.TIMEOUT, probe.sample(6100, 2316, 1080, state.width, state.height))
            state.finishProbe(unknownProbe)
            assertEquals(ExclusionState.FALLBACK_HYBRID, state.exclusion)
            state.finishProbe(ProbeResult(ProbeReason.OK))
            state.choose(Mode.AUTO)
            assertEquals(Mode.STORY, state.active)
            assertFalse(state.live)
        }
    }

    @Test fun identicalEventsPreserveFrozenScanAndLegacyRotationStillResizes() {
        val state = CaptureState()
        state.beginSession(31, true, 2280, 1080)
        state.choose(Mode.SCAN_PENDING)
        state.published()
        assertFalse(state.configurationChanged(2280, 1080))
        assertFalse(state.visibilityChanged(true))
        assertEquals(Mode.SCAN_FROZEN, state.active)
        assertTrue(state.configurationChanged(1080, 2280))
        assertEquals(1080, state.width)
        assertEquals(2280, state.height)
        assertEquals(Mode.STORY, state.active)
        assertEquals(ExclusionState.FALLBACK_HYBRID, state.exclusion)
    }

    @Test fun placementIsNeverLiveEvenWhenUserRequestsIt() {
        for (mode in listOf(Mode.STORY, Mode.HIDDEN, Mode.SCAN_FROZEN)) {
            val guard = OverlayExclusion(mode, true)
            guard.committed(true)
            guard.committed(false)
            assertFalse(guard.takeFrame())
            assertFalse(guard.inPlace)
        }
    }

    @Test fun exactlyOneScanRequiresTwoDifferentBlankWindowCommits() {
        for (place in listOf(false, true)) for (first in listOf(false, true)) {
            val guard = OverlayExclusion(Mode.SCAN_PENDING, place)
            assertFalse(guard.takeFrame())
            repeat(2) { assertFalse(guard.committed(first)) }
            assertFalse(guard.takeFrame())
            assertFalse(guard.inPlace)
            assertTrue(guard.committed(!first))
            assertTrue(guard.takeFrame())
            assertEquals(place, guard.inPlace)
            assertFalse(guard.committed(first))
            assertFalse(guard.takeFrame())
        }
    }

    @Test fun resumingStoryMustClearFrozenCaptionsBeforeReconnecting() {
        val guard = OverlayExclusion(Mode.STORY, requested = true, previousLayerVisible = true)
        assertTrue(guard.needsBlank)
        guard.committed(true)
        assertFalse(guard.takeFrame())
        guard.committed(false)
        assertTrue(guard.takeFrame())
        assertFalse(guard.inPlace)
    }

    @Test fun secondWindowFailureOnlyReleasesFirst() {
        val removed = mutableListOf<String>()
        val windows = OverlayWindows({ removed.add("layer") }, { removed.add("pill") })
        assertThrows(SecurityException::class.java) {
            windows.attach({}, { throw SecurityException() }, { fail() })
        }
        windows.close()
        assertEquals(listOf("layer"), removed)
    }

    @Test fun failedSetupReleasesBothEvenIfOneRemovalThrows() {
        val removed = mutableListOf<String>()
        val windows = OverlayWindows({ removed.add("layer") }, {
            removed.add("pill")
            if (removed.size == 1) throw IllegalStateException()
        })
        assertThrows(SecurityException::class.java) { windows.attach({}, {}, { throw SecurityException() }) }
        assertEquals(listOf("pill", "layer"), removed)
        windows.close()
        assertEquals(listOf("pill", "layer", "pill"), removed)
    }

    @Test fun independentCleanupContinuesAfterFailures() {
        val order = mutableListOf<Int>()
        releaseAll({ order.add(1); throw SecurityException() }, { order.add(2); error("stopped") }, { order.add(3) })
        assertEquals(listOf(1, 2, 3), order)
    }

    @Test fun unexpectedPreferenceTypesUseDefaultsAndFlagRepair() {
        val prefs = PreferenceReader { mapOf("provider" to 2, "terms" to false, "key" to setOf("a"), "valid" to "saved") }
        assertEquals("saved", prefs.string("valid", "default"))
        assertEquals("default", prefs.string("missing", "default"))
        assertFalse(prefs.damaged)
        for (key in listOf("provider", "terms", "key")) {
            assertEquals("default", prefs.string(key, "default"))
            assertTrue(prefs.damaged)
        }
    }
}
