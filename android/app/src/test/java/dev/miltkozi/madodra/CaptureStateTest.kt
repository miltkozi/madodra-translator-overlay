package dev.miltkozi.madodra

import org.junit.Assert.*
import org.junit.Test

class CaptureStateTest {
    @Test fun frozenScanCannotRepeatOnResizeOrVisibility() {
        for (visible in listOf(true, false)) {
            val state = CaptureState()
            state.choose(Mode.SCAN_PENDING)
            state.published()
            assertEquals(Mode.SCAN_FROZEN, state.active)
            state.displayChanged(visible)
            assertEquals(if (visible) Mode.STORY else Mode.HIDDEN, state.active)
            state.displayChanged(true)
            assertEquals(Mode.STORY, state.active)
            state.published()
            assertEquals(Mode.STORY, state.active)
        }
    }

    @Test fun pendingScanBelongsToTheTappedDisplay() {
        val state = CaptureState()
        state.choose(Mode.SCAN_PENDING)
        state.displayChanged(false)
        state.choose(Mode.SCAN_PENDING)
        state.displayChanged(true)
        assertEquals(Mode.STORY, state.active)
        state.choose(Mode.SCAN_PENDING)
        assertEquals(Mode.SCAN_PENDING, state.active)
        state.displayChanged()
        assertEquals(Mode.STORY, state.active)
        assertThrows(IllegalArgumentException::class.java) { state.choose(Mode.SCAN_FROZEN) }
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
        val guard = OverlayExclusion(Mode.STORY, requested = true, previousScanVisible = true)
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
