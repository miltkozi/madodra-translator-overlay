package dev.miltkozi.madodra

import org.junit.Assert.*
import org.junit.Test

class ScanLayoutTest {
    @Test fun singleTapRescansAndClearDoesNotTranslate() {
        val state = CaptureState()
        repeat(2) {
            assertEquals("UI 스캔", SCAN_LABEL)
            state.choose(scanTap())
            assertEquals(Mode.SCAN_PENDING, state.active)
            state.published()
            assertEquals(Mode.SCAN_FROZEN, state.active)
        }
        assertTrue(state.clearFrozen())
        assertEquals(Mode.UI_IDLE, state.active)
        assertFalse(state.clearFrozen())
        state.visibilityChanged(false)
        state.visibilityChanged(true)
        assertEquals(Mode.UI_IDLE, state.active)
        state.choose(scanTap())
        assertEquals(Mode.SCAN_PENDING, state.active)
    }

    @Test fun pillTracksActiveMode() {
        assertEquals(ActiveChip.STORY, Mode.STORY.chip)
        for (mode in listOf(Mode.SCAN_PENDING, Mode.SCAN_FROZEN, Mode.UI_IDLE))
            assertEquals(ActiveChip.UI, mode.chip)
        assertEquals(ActiveChip.HIDE, Mode.HIDDEN.chip)
    }

    @Test fun fullEraseLinesAndRubyControlBothTextAndMask() {
        val label = ScanLabel("폴란드", Box(804, 440, 70, 21), Box(751, 434, 170, 29),
            listOf(Box(749, 437, 179, 25), Box(773, 423, 60, 10)))
        val bounds = scanBounds(label, listOf(label), 2280, 1080)
        assertEquals(Box(744, 421, 189, 44), bounds.plate)
        assertEquals(bounds.plate, bounds.text)
        val protected = label.copy(erase = Box(0, 0, 0, 0))
        assertNull(scanBounds(protected, listOf(protected), 2280, 1080).plate)
    }

    @Test fun paddingRespectsBothFrameAndNeighbors() {
        val a = ScanLabel("A", Box(0, 0, 12, 20), Box(0, 0, 12, 20), emptyList())
        val b = a.copy(erase = Box(16, 0, 24, 20))
        val labels = listOf(a, b)
        assertEquals(Box(0, 0, 14, 22), scanBounds(a, labels, 40, 1080).plate)
        assertEquals(Box(14, 0, 26, 22), scanBounds(b, labels, 40, 1080).plate)
    }

    @Test fun coversClippedLastKanaWithoutFollowingASeparateRule() {
        val r = Box(735, 670, 207, 37)
        val label = ScanLabel("싱가포르", r, r, listOf(r))
        val bounds = scanBounds(label, listOf(label), 2280, 1080) { x, y ->
            if ((x in 941..960 && y in 685..690) || x >= 970) -1 else 0xff2a2524.toInt()
        }
        assertEquals(966, bounds.text.right)
    }

    @Test fun allFourSidesContributePerChannelMedians() {
        val r = Box(40, 40, 120, 30)
        val colors = intArrayOf(0xff003254.toInt(), 0xff14285a.toInt(), 0xff281e64.toInt(), 0xffff146e.toInt())
        val seen = mutableSetOf<Int>()
        val actual = perimeterColor(r, 220, 120) { x, y ->
            val side = when {
                y < r.y -> 0
                x < r.x -> 1
                y >= r.bottom -> 2
                x >= r.right -> 3
                else -> error("sampled the text")
            }
            seen.add(side)
            colors[side]
        }
        assertEquals(4, seen.size)
        assertEquals(0xff1e235f.toInt(), actual)
    }

    @Test fun brightInkContributionIsCancelledInCompositedColor() {
        val c = compensatedColor(0xff707070.toInt(), -1) and 255
        assertEquals(112f, c * OVERLAY_ALPHA + 255f * (1 - OVERLAY_ALPHA), 1f)
        assertEquals(0, compensatedColor(0xff242424.toInt(), -1) and 255)
        assertTrue(OVERLAY_ALPHA < .8f)
    }

    @Test fun monitorNeverReadsCaptionsOrPill() {
        val watch = FrozenWatch(2280, 1080, listOf(Box(735, 668, 231, 41)))
        val guard = Luma { x, y ->
            check(!(x in 735..965 && y in 668..708))
            check(!(x in 85..828 && y in 63..173))
            40
        }
        assertFalse(watch.changed(Box(85, 63, 744, 111), guard, guard))
    }

    @Test fun monitorDetectsScrollbarOrModalChangeButToleratesNoise() {
        val watch = FrozenWatch(2280, 1080, listOf(Box(735, 668, 231, 41)))
        val before = Luma { x, y -> if (x in 1613..1619 && y in 520..613) 225 else 44 }
        assertTrue(watch.changed(null, before) { x, y -> if (x in 1613..1619 && y in 623..716) 225 else 44 })
        assertTrue(watch.changed(null, before) { _, _ -> 140 })
        assertFalse(watch.changed(null, before) { x, y -> before.at(x, y) + 5 })
    }
}
