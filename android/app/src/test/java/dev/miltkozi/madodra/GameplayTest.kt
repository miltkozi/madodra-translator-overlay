package dev.miltkozi.madodra

import org.junit.Assert.*
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder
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

    @Test fun selectedTaskKeepsTheGripInTheSharedRegionAfterResize() {
        val task = CaptureArea(2316, 1080, 1920, 1080)
        val (left, top) = task.commonInsets(SafeArea(94)).clamp(94, 180, 84, 84, 2316, 1080)
        assertEquals(198, left)
        val touch = Box(left, top, 84, 84)
        val grip = PillState().gripBox(touch, 58)
        val plane = Plane(1280, 720, 1280 * 4, 4)
        val controls = PillFrame(touch, grip)
        val id = CaptureGeneration()
        assertTrue(acceptLiveFrame(id, controlsCaptured(plane, controls, 2316, 1080, task)) { fail() })
        val r = grip.fit(2316, 1080, 1280, 720, 1920, 1080)
        assertTrue(r.x >= 0)
        for (i in gripColors.indices) {
            val cy = r.y + (i + 1) * r.h / 4
            for (y in cy - 2..cy + 2) for (x in r.x + r.w / 2 - 2..r.x + r.w / 2 + 2)
                plane.bytes.putInt(y * plane.row + x * 4, gripColors[i] shl 8)
        }
        assertEquals(true, controlsCaptured(plane, controls, 2316, 1080, task))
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

    @Test fun hybridMaskCoversActualBarOutwardIncludingLayerOriginAndLetterboxing() {
        val bar = SafeArea(left = 94).subtitle(2316, 1080)
        assertEquals(Box(279, 108, 1851, 151), bar)
        val mask = bar.onScreen(Box(0, 0, 2316, 1080)).fitMask(2316, 1080, 1544, 720)
        assertEquals(Box(186, 72, 1234, 101), mask)
        assertEquals(173, mask.bottom)
        val shifted = bar.onScreen(Box(1, 2, 2316, 1080)).fitMask(2316, 1080, 1544, 740)
        assertEquals(Box(186, 83, 1235, 101), shifted)
    }

    @Test fun portraitLayoutCannotArmLandscapeMaskAndLaterOffsetForcesRefresh() {
        val layout = SubtitleLayout(2316, 1080)
        val safe = SafeArea(left = 94)
        var restarts = 0
        fun watch() = layout.watch(2316, 1080) { restarts++ }?.fitMask(2316, 1080, 1544, 720)
        assertNull(watch())
        val portrait = Box(0, 0, 1080, 2316)
        assertTrue(layout.preDraw(portrait, safe.subtitle(portrait.w, portrait.h)))
        assertNull(watch())
        val landscape = Box(0, 0, 2316, 1080)
        val bar = safe.subtitle(landscape.w, landscape.h)
        assertTrue(layout.preDraw(landscape, bar))
        assertNull(layout.watch(1080, 2316) { fail() })
        assertEquals(Box(186, 72, 1234, 101), watch())
        assertTrue(layout.preDraw(landscape, bar))
        assertEquals(0, restarts)
        assertFalse(layout.preDraw(landscape.copy(x = 3, y = 6), bar))
        assertEquals(1, restarts)
        assertEquals(Box(188, 76, 1234, 101), watch())
        assertFalse(layout.preDraw(portrait, safe.subtitle(portrait.w, portrait.h)))
        assertNull(watch())
        assertEquals(2, restarts)
    }

    @Test fun motionExtendsSettleChecksAndStoryImmediatelyResumes() {
        val cadence = LiveCadence(Mode.AUTO)
        val change = Decision(0, true, emptyList(), ui = true, nextDueMs = 400)
        for (t in 0L..2000L step 200L) {
            cadence.observe(change, t)
            assertEquals(200L, cadence.delay(0, t))
        }
        cadence.observe(change.copy(clear = false, nextDueMs = 200), 2200)
        assertEquals(1L, cadence.delay(0, 2399))
        assertEquals(300L, cadence.delay(0, 2400))
        assertEquals(1000L, cadence.delay(3, 2400))
        cadence.observe(change, 2500)
        cadence.observe(change.copy(ui = false), 2600)
        assertEquals(160L, cadence.delay(0, 2600))
    }

    @Test fun idleMenusRampDownAndPublicationMotionAndRetryResetDelay() {
        val cadence = LiveCadence(Mode.AUTO)
        val menu = Decision(0, false, emptyList(), ui = true)
        cadence.observe(menu, 0)
        assertEquals(300L, cadence.delay(0, 999))
        assertEquals(350L, cadence.delay(0, 1000))
        assertEquals(400L, cadence.delay(0, 2000))
        assertEquals(425L, cadence.delay(1, 2000))
        assertEquals(500L, cadence.delay(2, 2000))
        assertEquals(1000L, cadence.delay(3, 2000))
        cadence.published()
        assertEquals(300L, cadence.delay(0, 2010))
        repeat(2) { assertTrue(cadence.shouldIngest(false, 1, false)) }
        assertFalse(cadence.shouldIngest(false, 1, false))
        cadence.observe(menu, 2100)
        assertTrue(cadence.shouldIngest(false, 1, true))
        assertEquals(300L, cadence.delay(0, 4500))
        cadence.observe(menu.copy(clear = true, nextDueMs = 400), 4600)
        assertEquals(200L, cadence.delay(0, 4600))
        assertEquals(250L, cadence.delay(1, 4600))
        cadence.observe(menu.copy(clear = true, nextDueMs = 400), 4700, darkFrame = true)
        cadence.observe(menu.copy(clear = true, nextDueMs = 400), 6700, darkFrame = true)
        assertEquals(400L, cadence.delay(0, 6700))
        cadence.observe(menu.copy(clear = true, nextDueMs = 400), 7100)
        assertEquals(200L, cadence.delay(0, 7100))
    }

    @Test fun identicalProducerFramesBackOffAndPopupRestoresCadenceBeforeNativeClear() {
        val cadence = LiveCadence(Mode.AUTO)
        val menu = Decision(0, false, emptyList(), ui = true)
        val frame = Plane(384, 192, 2320, 6)
        val source = ByteBuffer.allocate(frame.h * frame.row)
        fun poll(now: Long) {
            frame.copy(source)
            assertTrue(cadence.shouldIngest(true, 1, false, frame))
            cadence.observe(menu, now)
        }
        for (now in 0L..2400L step 300L) {
            source.put(frame.row - 1, (now / 300).toByte())
            source.put(frame.row + frame.pixel + 3, (now / 300).toByte())
            poll(now)
        }
        assertEquals(400L, cadence.delay(0, 2400))
        for (y in 58..84) for (x in 206..270)
            source.putInt(y * frame.row + x * frame.pixel, 0x2288bbff)
        poll(2800)
        assertEquals(300L, cadence.delay(0, 2800))
        assertTrue(cadence.shouldIngest(false, 1, false, frame))
    }

    @Test fun twoPixelPopupBorderRestoresNormalCadenceOnFullSizeFrame() {
        val cadence = LiveCadence(Mode.AUTO)
        val menu = Decision(0, false, emptyList(), ui = true)
        val frame = Plane(1544, 720, 1544 * 4, 4)
        val source = ByteBuffer.allocateDirect(frame.h * frame.row)
        fun poll(now: Long) {
            frame.copy(source)
            assertTrue(cadence.shouldIngest(true, 1, false, frame))
            cadence.observe(menu, now)
        }
        for (now in 0L..2400L step 300L) poll(now)
        assertFalse(frame.rgbChanged)
        assertEquals(400L, cadence.delay(0, 2400))
        var count = 0
        for (y in 210..349) for (x in 400..719) {
            if (x in 402..717 && y in 212..347) continue
            source.putInt(y * frame.row + x * 4, 0x12345600)
            count++
        }
        assertEquals(1824, count)
        poll(2800)
        assertTrue(frame.rgbChanged)
        assertEquals(300L, cadence.delay(0, 2800))
        assertEquals(source, frame.bytes)
        poll(3100)
        assertFalse(frame.rgbChanged)
        assertTrue(cadence.shouldIngest(false, 1, false, frame))
    }

    @Test fun rgbComparisonCoversBothPackedLanesOddTailStridesAndSourceOrder() {
        for (pixel in listOf(4, 6)) for (padding in listOf(0, 5)) {
            val row = 3 * pixel + padding
            val plane = Plane(3, 2, row, pixel)
            val source = ByteBuffer.allocateDirect(3 + row + 2 * pixel + 4).order(ByteOrder.LITTLE_ENDIAN)
            source.position(3)
            plane.copy(source)
            for (x in 0..2) for (channel in 0..2) {
                val index = 3 + row + x * pixel
                source.put(index + 3, (channel + 1).toByte())
                if (padding != 0) source.put(3 + row - 1, 42)
                if (pixel == 6) source.put(3 + 4, 31)
                plane.copy(source)
                assertFalse(plane.rgbChanged)
                assertEquals(source.get(index + 3), plane.bytes.get(index))
                source.put(index + channel, 1)
                plane.copy(source)
                assertTrue(plane.rgbChanged)
                assertEquals(1, plane.bytes.get(index - 3 + channel).toInt())
                assertEquals(3, source.position())
                assertEquals(ByteOrder.LITTLE_ENDIAN, source.order())
            }
        }
    }

    @Test fun popupJustAfterStationaryPollIsObservedTwiceBeforeItDisappears() {
        for (secondFresh in listOf(false, true)) {
            val cadence = LiveCadence(Mode.AUTO)
            val menu = Decision(0, false, emptyList(), ui = true)
            cadence.observe(menu, 0)
            val lastPoll = 2000L
            val first = lastPoll + cadence.delay(0, lastPoll)
            assertEquals(2400L, first)
            assertTrue(cadence.shouldIngest(true, 1, false))
            cadence.observe(menu, first) // first tile observation, no native clear yet
            val second = first + cadence.delay(0, first)
            assertEquals(2700L, second)
            assertTrue(second < lastPoll + 750)
            assertTrue(cadence.shouldIngest(secondFresh, 1, false))
        }
    }

    @Test fun blackoutBackoffIsBoundedAndCinemaAndStoryResumeImmediately() {
        val frame = Plane(40, 50, 168, 4)
        val source = ByteBuffer.allocate(50 * 168)
        for (i in 0 until source.capacity() step 4) source.putInt(i, 0x000000ff)
        frame.copy(source)
        assertTrue(frame.isDark())
        val empty = Decision(0, false, emptyList(), ui = false)
        for (mode in listOf(Mode.AUTO, Mode.STORY)) {
            val cadence = LiveCadence(mode)
            cadence.observe(empty, 0, frame.isDark())
            assertEquals(160L, cadence.delay(0, 999))
            assertEquals(200L, cadence.delay(0, 1000))
            assertEquals(listOf(240L, 330L, 480L, 1000L), (0..3).map { cadence.delay(it, 3000) })
            cadence.observe(empty.copy(crop = Box(0, 40, 40, 10)), 3100, true)
            assertEquals(listOf(160L, 250L, 400L, 1000L), (0..3).map { cadence.delay(it, 3100) })
            cadence.observe(empty, 3200, true)
            cadence.observe(empty.copy(ticket = 1), 6000, true)
            assertEquals(160L, cadence.delay(0, 6000))
        }
        for (x in listOf(5, 7, 9)) source.putInt(7 * 168 + x * 4, 0x000008ff)
        frame.copy(source)
        assertFalse(frame.isDark())
        frame.mask(Box(5, 7, 1, 1))
        assertTrue(frame.isDark())
    }
}
