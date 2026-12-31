package dev.miltkozi.madodra

import kotlin.math.roundToInt
import org.json.JSONArray
import org.junit.Assert.*
import org.junit.Test

class ScanLayoutTest {
    @Test fun resultHeadingAndIndentedTitleKeepTheirLeftEdgesButRewardStaysCentered() {
        fun row(box: Box) = ScanLabel("번역", box, box, listOf(box))
        val header = row(Box(472, 214, 135, 21))
        val title = row(Box(496, 263, 445, 29))
        val reward = row(Box(735, 495, 74, 18))
        val all = listOf(header, title, reward)
        val padded = header.ink.expand(6, 5, 1544, 720)
        assertEquals(Box(472, 214, 141, 21), header.leftColumn(all, padded))
        assertEquals(title.ink, title.leftColumn(all, title.ink))
        assertNull(reward.leftColumn(all, reward.ink))
        assertNull(header.leftColumn(listOf(header, row(Box(325, 263, 430, 29))), padded))
    }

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

    @Test fun rubyExpandsOnlyEraseMask() {
        val label = ScanLabel("폴란드", Box(804, 440, 70, 21), Box(751, 434, 170, 29),
            listOf(Box(749, 437, 179, 25)), ruby = listOf(Box(773, 423, 60, 10)))
        val bounds = scanBounds(label, listOf(label), 2280, 1080)
        assertEquals(Box(744, 421, 189, 44), bounds.plate)
        assertEquals(label.placement, bounds.text)
        assertEquals(25, label.glyphHeight)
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
        assertEquals(966, requireNotNull(bounds.plate).right)
        assertEquals(r, bounds.text)
    }

    @Test fun overlappingNativeErasePaddingLeavesNoExposedGlyphRows() {
        fun label(y: Int): ScanLabel {
            val glyphs = Box(200, y, 100, 24)
            return ScanLabel("UI", glyphs, Box(190, y - 5, 120, 34), listOf(glyphs))
        }
        val labels = listOf(label(100), label(126))
        val bounds = labels.map { scanBounds(it, labels, 1544, 720) }
        val plates = bounds.map { requireNotNull(it.plate) }
        assertEquals(125, plates[0].bottom)
        assertEquals(125, plates[1].y)
        assertTrue(bounds.all { it.extensions.isEmpty() })
        for (y in 100 until 150) for (x in 200 until 300) {
            assertEquals(1, plates.count { x in it.x until it.right && y in it.y until it.bottom })
        }
    }

    @Test fun shallowOverlapOnMagicReleaseKeepsTheFullStatRow() {
        fun label(r: Box) = ScanLabel("능력치", r, r, listOf(r))
        val above = label(Box(169, 358, 104, 39))
        val stat = label(Box(170, 393, 189, 33))
        val bounds = scanBounds(stat, listOf(above, stat), 1544, 720)
        assertTrue(bounds.text.x <= stat.ink.x && bounds.text.right >= stat.ink.right)
        assertEquals(above.ink.bottom, bounds.text.y)
        assertTrue(bounds.extensions.none {
            it.x < above.ink.right && it.right > above.ink.x && it.y < above.ink.bottom && it.bottom > above.ink.y
        })
    }

    @Test fun multilineCornerClipsOnlyActualNeighborGlyphs() {
        val upper = Box(613, 539, 310, 24)
        val lower = Box(613, 592, 238, 24)
        val label = ScanLabel("대사", upper, upper.union(lower), listOf(upper, lower))
        val glyph = Box(854, 592, 20, 24)
        val other = ScanLabel("UI", glyph, Box(844, 587, 40, 34), listOf(glyph))
        val bounds = scanBounds(label, listOf(label, other), 1544, 720)
        val plates = listOf(requireNotNull(bounds.plate)) + bounds.extensions
        for (y in 592 until 616) {
            assertTrue(plates.any { 850 in it.x until it.right && y in it.y until it.bottom })
            assertFalse(plates.any { 854 in it.x until it.right && y in it.y until it.bottom })
        }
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

    @Test fun cinemaPatchCoversBothBaselinesAndClippedOuterStrokes() {
        val data = JSONArray("""[{"text":{"target":"마법소녀의 경험\n그들이 살아온 증거"},
            "placement":[1,2,3,4],"erase":[0,0,0,0],"lines":[[619,539,304,24],[613,592,238,24]],"ruby":[]}]""")
        val captions = readCaptions(data, 1544, 720, true, true, null, { x, y ->
            if ((x in 613..624 || x in 920..929) && y in 545..555) -1 else 0xff29231c.toInt()
        }) { r, bg ->
            assertEquals(moviePlate, bg)
            assertTrue(r.x <= 613 && r.right > 929 && r.y <= 539 && r.bottom >= 616)
            null
        }
        val screen = captions.single().placement.fit(1544, 720, 2316, 1080)
        assertTrue(screen.x <= 919 && screen.right >= 1395 && screen.bottom >= 924)
    }

    @Test fun expandedMultilineCornerNeverPaintsAProtectedNeighbor() {
        val upper = Box(619, 539, 304, 24)
        val lower = Box(613, 592, 238, 24)
        val label = ScanLabel("대사", upper, upper.union(lower), listOf(upper, lower))
        val neighbor = Box(922, 592, 11, 24)
        val protected = ScanLabel("button", neighbor, Box(0, 0, 0, 0), emptyList())
        val pixel = { x: Int, y: Int -> if (x in 920..929 && y in 545..555) -1 else 0xff29231c.toInt() }
        assertEquals(933, scanBounds(label, listOf(label), 1544, 720, pixel = pixel).plate!!.right)
        val bounds = scanBounds(label, listOf(label, protected), 1544, 720, pixel = pixel)
        val plates = listOf(requireNotNull(bounds.plate)) + bounds.extensions
        fun covered(x: Int, y: Int) = plates.count { x in it.x until it.right && y in it.y until it.bottom }
        assertTrue(bounds.text.right <= neighbor.x)
        for (y in neighbor.y until neighbor.bottom) for (x in neighbor.x until neighbor.right)
            assertEquals(0, covered(x, y))
        assertEquals(1, covered(929, 550))
        assertEquals(1, covered(850, 615))

        val data = JSONArray("""[{"text":{"target":"대사"},"placement":[613,539,310,77],
            "erase":[613,539,310,77],"lines":[[619,539,304,24],[613,592,238,24]],"ruby":[]},
            {"text":{"target":"button"},"placement":[922,592,11,24],"erase":[0,0,0,0],"lines":[],"ruby":[]}]""")
        val patches = mutableListOf<Box>()
        val result = readCaptions(data, 1544, 720, true, false, null, pixel) { r, _ -> patches.add(r); null }
        assertEquals(plates, patches)
        assertEquals(bounds.extensions, result.first().extensions.map { it.placement })
        assertTrue(result.last().extensions.isEmpty())
    }

    @Test fun inverseOfEvenCaptureFitPreservesFractionalEdges() {
        val (w, h) = captureSize(2992, 1344)
        assertEquals(1602 to 720, w to h)
        val transform = CaptureTransform(2992, 1344, w, h)
        val scale = 1602.0 / 2992
        val padY = (720 - 1344 * scale) / 2
        for (x in listOf(0, 613, 929, 1602))
            assertEquals(x / scale, transform.displayX(x).toDouble(), .0002)
        for (y in listOf(0, 539, 592, 616, 720))
            assertEquals((y - padY) / scale, transform.displayY(y).toDouble(), .0002)
        assertEquals(2992, transform.displayBox(Box(0, 0, w, h)).right)
    }

    @Test fun darkPlatesCancelEverySourceLevelAndRetainLightUi() {
        val data = JSONArray("""[{"text":{"target":"테스트"},"placement":[20,20,90,24],
            "erase":[20,20,90,24],"lines":[[20,20,90,24]],"ruby":[]}]""")
        fun background(story: Boolean, rgb: Int) = readCaptions(data, 180, 90, true, story, null,
            { _, _ -> rgb }) { _, _ -> null }.single().background
        for (story in listOf(true, false)) {
            val bg = background(story, 0xff41231c.toInt())
            assertEquals(0xff413636.toInt(), bg)
            for (source in 0..255) {
                val paint = compensatedColor(bg, source * 0x010101)
                for (shift in listOf(0, 8, 16)) {
                    val blended = (paint ushr shift and 255) * OVERLAY_ALPHA + source * (1 - OVERLAY_ALPHA)
                    assertEquals(bg ushr shift and 255, blended.roundToInt())
                }
            }
        }
        for (rgb in listOf(0xffefefef.toInt(), 0xffffcc10.toInt())) {
            val bg = background(false, rgb)
            for (source in listOf(0, 90, 239, 255)) {
                val paint = compensatedColor(bg, source * 0x010101)
                for (shift in listOf(0, 8, 16)) {
                    val composite = (paint ushr shift and 255) * OVERLAY_ALPHA + source * (1 - OVERLAY_ALPHA)
                    assertEquals(bg ushr shift and 255, composite.roundToInt())
                }
            }
        }
    }

    @Test fun rosterPaddingNearPortraitCannotStealNameOrTitle() {
        val title = Box(975, 230, 125, 32)
        val name = Box(975, 249, 77, 34)
        val labels = listOf(
            ScanLabel("스트라다", title, Box(962, 224, 151, 44), listOf(title), leading = true, inkHeight = 14),
            ScanLabel("타마키 이로하", name, Box(961, 243, 105, 35), listOf(name),
                leading = true, inkHeight = 12, eraseBottom = 278))
        for (label in labels) {
            val bounds = scanBounds(label, labels, 1544, 720)
            assertTrue(bounds.text.w >= 75)
            assertTrue(bounds.text.h >= label.glyphHeight)
        }
    }

    @Test fun sourceMetricsSurviveParsingAndFinalPaddingNeverTouchesExp() {
        val data = JSONArray("""[{"text":{"target":"이름"},"placement":[20,30,90,30],
            "erase":[10,16,110,39],"lines":[[20,30,90,30]],"ruby":[[20,16,50,12]],
            "leading":true,"singleLine":true,"inkHeight":18,"eraseBottom":55}]""")
        fun read() = readCaptions(data, 320, 180, true, false, null, { _, _ -> 0 }) { r, _ ->
            assertTrue(r.bottom <= 55)
            null
        }.single()
        val caption = read()
        assertTrue(caption.singleLine && caption.leading)
        assertEquals(18, caption.glyphHeight)
        assertEquals(Box(20, 30, 90, 25), caption.textBox)
        assertEquals(55, caption.placement.bottom)
        val row = data.getJSONObject(0)
        row.remove("inkHeight")
        assertEquals(30, read().glyphHeight)
        for (value in listOf(-1, 181, "18", 1.2)) {
            row.put("inkHeight", value)
            assertThrows(IllegalArgumentException::class.java) { read() }
        }
        row.remove("inkHeight")
        row.put("placement", JSONArray("[1,2,3]"))
        assertThrows(IllegalArgumentException::class.java) { read() }
    }

    @Test fun selectedTaskAndDisplayUseTheSameMaskAndCaptionCoordinates() {
        val area = CaptureArea(2316, 1080, 1920, 1080)
        val capture = Box(0, 0, 1280, 720)
        val window = Box(198, 0, 1920, 1080)
        assertEquals(window, area.transform(1280, 720).displayBox(capture))
        assertEquals(capture, area.mask(window, 1280, 720))
        assertEquals(SafeArea(), area.insets(SafeArea(94), 1280, 720))
        val state = CaptureState()
        state.beginSession(35, true, 2316, 1080)
        assertTrue(state.resize(1920, 1080))
        assertTrue(state.configurationChanged(2316, 1080, density = 400))
        assertFalse(state.configurationChanged(2316, 1080, density = 400))
        assertTrue(state.configurationChanged(2316, 1080, shown = SafeArea(94)))
        assertEquals(1920, state.width)
        state.choose(Mode.SCAN_PENDING)
        state.published(false)
        assertEquals(Mode.UI_IDLE, state.active)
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
