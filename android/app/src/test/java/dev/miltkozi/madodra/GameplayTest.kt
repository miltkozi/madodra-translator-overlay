package dev.miltkozi.madodra

import org.junit.Assert.*
import org.junit.Test
import kotlin.math.roundToInt

class GameplayTest {
    @Test fun compositorOffsetsMoveBothGripAndFallbackMaskWithoutResizing() {
        val state = PillState()
        for (shift in listOf(0, 90)) {
            val pill = screenBounds(90, 90) { it[0] = 120 + shift; it[1] = 30 }
            val touch = screenBounds(84, 84) { it[0] = 123 + shift; it[1] = 33 }
            val grip = state.gripBox(touch, 60)
            // A letterboxed capture has an additional 54 px vertical offset.
            assertEquals(Box(60 + shift / 2, 69, 45, 45), pill.fit(2316, 1080, 1158, 648))
            assertEquals(Box(68 + shift / 2, 77, 30, 30), grip.fit(2316, 1080, 1158, 648))
        }
    }

    @Test fun bubbleStartsCompactAndCollapsesOnActionOrTimeout() {
        val pill = PillState()
        assertFalse(pill.expanded)
        assertEquals(.52f, pill.alpha)
        pill.open(100)
        assertEquals(.88f, pill.alpha)
        pill.expire(4099)
        assertTrue(pill.expanded)
        pill.open(4000)
        pill.expire(4100)
        assertTrue(pill.expanded)
        pill.expire(8000)
        assertFalse(pill.expanded)
        pill.open(8100)
        pill.collapse()
        assertEquals(.52f, pill.alpha)
    }

    @Test fun compactGripSurvivesProjectionWithTransparentTouchPadding() {
        val state = PillState()
        val diameter = (GRIP_DP * 2.625).roundToInt()
        val size = (GRIP_TOUCH_DP * 2.625).roundToInt()
        assertEquals(58, diameter)
        assertEquals(84, size)
        val plane = Plane(1544, 720, 1544 * 4 + 16, 4)
        for (offset in 0..2) {
            val touch = Box(94 + offset, 180 + offset, size, size)
            val grip = state.gripBox(touch, diameter)
            val scaled = grip.fit(2316, 1080, 1544, 720)
            assertTrue(scaled.h in 38..39)
            // Render circles independently of the integer sampling points, at
            // the center of each projected pixel over a white game frame.
            for (y in scaled.y until scaled.bottom) for (x in scaled.x until scaled.right) {
                val dx = (x + .5) * 1.5 - touch.x - size * .5
                val dy = (y + .5) * 1.5 - touch.y - size * .5
                val dot = gripColors.indices.firstOrNull {
                    val delta = dy - (it - 1) * diameter / 4.0
                    dx * dx + delta * delta <= diameter * diameter / 169.0
                }
                val color = if (dot == null) 0xff272538.toInt() else gripColors[dot]
                for (channel in 0..2) {
                    val value = color ushr (16 - channel * 8) and 255
                    val blended = value * state.alpha + 255 * (1 - state.alpha)
                    plane.bytes.put(y * plane.row + x * plane.pixel + channel, blended.roundToInt().toByte())
                }
            }
            assertEquals(true, gripCaptured(plane, grip, 2316, 1080))
            assertEquals(false, gripCaptured(plane, touch, 2316, 1080))
            assertEquals(false, gripCaptured(plane, grip.copy(x = grip.x + 12), 2316, 1080))
            assertNull(gripCaptured(plane, null, 2316, 1080))
            assertNull(gripCaptured(plane, grip.copy(w = 8), 2316, 1080))
            assertNull(gripCaptured(plane, grip.copy(x = -20), 2316, 1080))
        }
        state.open(100)
        val expanded = Box(94, 180, diameter, 105)
        assertEquals(expanded, state.gripBox(expanded, diameter))
    }

    @Test fun gripSurvivesBothOpacitiesAndRejectsSolidScenery() {
        for (opacity in listOf(.52f, .88f)) for (bg in listOf(0, 0xffffff, 0x351940)) {
            assertTrue(gripColors.indices.all { i ->
                val blended = (0..2).sumOf { n ->
                    val shift = n * 8
                    val component = gripColors[i] ushr shift and 255
                    (component * opacity + (bg ushr shift and 255) * (1 - opacity)).toInt() shl shift
                }
                matchesGripColor(i, blended)
            })
        }
        for (color in gripColors) assertFalse(gripColors.indices.all { matchesGripColor(it, color) })
    }

    @Test fun isolatedPixelsAndMissingPlateCannotRevokeLive() {
        val area = Box(110, 80, 40, 40)
        fun match(radius: Int, background: Int) = matchesGrip(area) { x, y ->
            val dot = (0..2).firstOrNull { kotlin.math.abs(y - 90 - 10 * it) <= radius }
            if (dot != null && kotlin.math.abs(x - 130) <= radius) gripColors[dot] else background
        }
        assertFalse(match(0, 0x272538))
        assertFalse(match(2, 0xffffff))
        assertTrue(match(2, 0x272538))
    }

    @Test fun capturePreserves720pShortEdgeAndCutoutAlignment() {
        assertEquals(8f, CAPTURE_HZ)
        assertEquals(1544 to 720, captureSize(2316, 1080))
        assertEquals(720 to 1544, captureSize(1080, 2316))
        assertEquals(1280 to 720, captureSize(1920, 1080))
        assertEquals(960 to 540, captureSize(960, 540))
        val safe = SafeArea(94).scale(2316, 1080, 1544, 720).storyInsets(1544, 720)
        assertEquals(SafeArea(63, 0, 63, 0), safe)
        val original = Box(198, 0, 1920, 1080)
        val game = original.fit(2316, 1080, 1544, 720)
        assertEquals(Box(132, 0, 1280, 720), game)
        assertEquals(original, game.scaled(1544, 720, 2316, 1080))
    }

    @Test fun motionExtendsSettleChecksAndStoryImmediatelyResumes() {
        val cadence = LiveCadence(Mode.AUTO)
        val change = Decision(0, true, emptyList(), ui = true)
        for (t in 0L..2000L step 200L) {
            cadence.observe(change, t)
            assertEquals(200L, cadence.delay(0, t))
        }
        cadence.observe(change.copy(clear = false), 2200)
        assertEquals(200L, cadence.delay(0, 2399))
        assertEquals(300L, cadence.delay(0, 2400))
        assertEquals(1000L, cadence.delay(3, 2400))
        cadence.observe(change, 2500)
        cadence.observe(change.copy(ui = false), 2600)
        assertEquals(160L, cadence.delay(0, 2600))
    }
}
