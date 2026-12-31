package dev.miltkozi.madodra

import android.graphics.Bitmap
import com.google.android.gms.tasks.TaskCompletionSource
import java.util.concurrent.CompletableFuture
import java.util.concurrent.Executor
import java.util.concurrent.Semaphore
import java.util.concurrent.TimeUnit
import java.util.concurrent.TimeoutException
import org.json.JSONArray
import org.junit.Assert.*
import org.junit.Test

class SubtitleTest {
    @Test fun nativeConfidenceOnlyPromotesUnavailableZero() {
        assertEquals(1f, nativeConfidence(0f), 0f)
        for (score in listOf(Float.MIN_VALUE, .25f, 1f)) assertEquals(score, nativeConfidence(score), 0f)
        for (score in listOf(-.01f, 1.01f, Float.NaN, Float.NEGATIVE_INFINITY, Float.POSITIVE_INFINITY))
            assertThrows(IllegalArgumentException::class.java) { nativeConfidence(score) }
    }

    private val strip = Box(183, 626, 1178, 80)
    private val black = 0xff000000.toInt()
    private val pink = 0xffe9cada.toInt()
    private val view = Box(132, 0, 1280, 720)
    private val good = Line("急がないと…", 693, 660, 156, 24, .9f)
    private val upper = Box(613, 539, 316, 24)
    private val lower = Box(613, 592, 240, 24)
    private val dialogue = Line("魔法少女の経験そのもので", upper.x, upper.y, upper.w, upper.h)
    private val tail = Line("彼女たちが生きた証", lower.x, lower.y, lower.w, lower.h, .95f)
    private val story = Decision(1L, false, listOf(view.x, view.y, view.w, view.h), false,
        firstLine = upper, secondLine = lower, dialogue = Box(332, 526, 880, 107))

    @Test fun joinedStrongFragmentsPreventAWeakerRetry() {
        val left = tail.copy(text = "彼女たち", x = 613, width = 110)
        val right = tail.copy(text = "が生きた証", x = 743, width = 110)
        var calls = 0
        for (lines in listOf(listOf(dialogue, left, right), listOf(dialogue, right, left))) {
            assertSame(lines, recoverSecondLine(lines, story) {
                calls++
                listOf(tail.copy(x = 615, width = 224, confidence = .41f))
            })
        }
        assertEquals(0, calls)
        // Two detections of the same 110px fragment cover less than half.
        assertEquals(listOf(dialogue, tail), recoverSecondLine(listOf(dialogue, left, left), story) { listOf(tail) })
    }

    @Test fun shortBottomEdgeRetryCannotDisplaceValidOriginal() {
        val ticket = story.copy(secondLine = lower.copy(y = 609))
        val original = listOf(dialogue, tail.copy(y = 609, confidence = .41f))
        val clipped = tail.copy(y = 621, height = 12)
        assertSame(original, recoverSecondLine(original, ticket) { listOf(clipped) })
        for (valid in listOf(clipped.copy(y = 620), clipped.copy(y = 615, height = 18))) {
            assertEquals(listOf(dialogue, valid), recoverSecondLine(original, ticket) { listOf(valid) })
        }
    }

    @Test fun weakFullLineSurvivesTwoIndividuallyIneligibleRetryFragments() {
        val original = listOf(dialogue, tail.copy(confidence = .41f))
        val result = recoverSecondLine(original, story) {
            listOf(tail.copy(text = "彼女たち", width = 110, confidence = .51f),
                tail.copy(text = "が生きた証", x = 743, width = 110, confidence = .50f))
        }
        assertSame(original, result)
        for (label in listOf("閉じる", "次へ", "第３階層")) {
            assertSame(original, recoverSecondLine(original, story) { listOf(tail.copy(text = label)) })
        }
    }

    @Test fun onePixelOverlapCannotSuppressRecovery() {
        val fragment = tail.copy(x = lower.right - 1, width = 24, text = "証")
        val lines = recoverSecondLine(listOf(dialogue, fragment), story) { listOf(tail) }
        assertEquals(listOf(dialogue, tail), lines)
    }

    @Test fun narrationAndUiNeverAuthorizeASecondDialogueRead() {
        val narration = Line("遠い記憶", 652, 346, 240, 28)
        for (first in listOf(narration, dialogue.copy(text = "閉じる"), dialogue.copy(confidence = .41f),
            dialogue.copy(text = "AUTO"), dialogue.copy(width = 3, height = 11))) {
            val original = listOf(first, tail.copy(text = "閉じる", confidence = .41f))
            assertSame(original, recoverSecondLine(original, story) { error("unexpected retry") })
        }
    }

    @Test fun missingCinemaBaselineRetriesOnceInFullFrameCoordinates() {
        val first = listOf(Line("???", 749, 499, 46, 16), dialogue)
        val ink = Box(613, 592, 238, 24)
        val second = Line("彼女たちが生きた証", ink.x, ink.y, ink.w, ink.h, .95f)
        val ticket = story.copy(secondLine = ink)
        assertSame(first, recoverSecondLine(first, ticket.copy(secondLine = null)) { error("no second baseline") })
        val complete = first + second
        assertSame(complete, recoverSecondLine(complete, ticket) { error("already complete") })
        for (lines in listOf(first, first + second.copy(text = "noise"), first + second.copy(confidence = .51f))) {
            var calls = 0
            val result = recoverSecondLine(lines, ticket) {
                calls++
                val crop = SubtitleCrop(it.expand(it.h, it.h / 2, 1544, 720), true)
                val restored = crop.restore(second.copy(x = 48, y = crop.top + 24, width = 476, height = 48))
                listOf(first.last(), requireNotNull(restored))
            }
            assertEquals(1, calls)
            assertEquals(complete, result)
        }
        val weak = first + second.copy(confidence = .38f)
        assertSame(weak, recoverSecondLine(weak, ticket) { listOf(second.copy(text = "noise")) })
        assertSame(weak, recoverSecondLine(weak, ticket) { listOf(second.copy(confidence = .21f)) })
        assertSame(weak, recoverSecondLine(weak, ticket) { listOf(second.copy(width = 45)) })
    }

    @Test fun optionalFailuresPreservePrimaryDialogueAndSubtitleButRespectCancellation() {
        val primary = listOf(dialogue)
        val weak = listOf(good.copy(confidence = .49f))
        for (error in listOf(DynamicDetectorCooldown(2000), IllegalStateException("nonfinite_output"),
            ai.onnxruntime.OrtException("auxiliary"))) {
            assertSame(primary, recoverSecondLine(primary, story) { throw error })
            val result = chooseSubtitle(true, view, { true }) { if (it) weak else throw error }
            assertTrue(result.inverted)
            assertSame(weak, result.lines)
            assertSame(error, assertThrows(Exception::class.java) {
                chooseSubtitle(true, view, { true }) { if (it) emptyList() else throw error }
            })
        }
        for (error in listOf(TimeoutException(), java.util.concurrent.CancellationException(), InterruptedException(),
            OcrInitException(IllegalStateException()))) {
            assertSame(error, assertThrows(Exception::class.java) {
                recoverSecondLine(primary, story) { throw error }
            })
            assertSame(error, assertThrows(Exception::class.java) {
                chooseSubtitle(true, view, { true }) { if (it) weak else throw error }
            })
        }
    }

    @Test fun stalledOptionalMlKitPassStopsCaptureBeforeTheSlotCanBeReturned() {
        // Tasks.await checks Android's Looper. On the JVM use a timed future
        // for the wait, with the real Google Task controlling completion.
        val signal = TaskCompletionSource<List<Line>>()
        val result = CompletableFuture<List<Line>>()
        val direct = Executor { it.run() }
        signal.task.addOnCompleteListener(direct) { result.complete(it.result) }
        val engine = object : OcrEngine {
            override fun recognize(bitmap: Bitmap): List<Line> = error("unused")
            override fun whenIdle(action: () -> Unit) {
                signal.task.addOnCompleteListener(direct) { action() }
            }
            override fun close() = Unit
        }
        val generation = CaptureGeneration().apply { select(7) }
        val pool = ImagePool({ _, _ -> Any() }, {})
        val slot = Semaphore(1)
        slot.acquire()
        val capture = pool.acquire(48, 12)
        var finishes = 0
        try {
            chooseSubtitle(true, view, { generation.valid(7) }) { inverted ->
                if (inverted) listOf(good.copy(confidence = .49f)) else result.get(20, TimeUnit.MILLISECONDS)
            }
            fail("optional timeout was swallowed")
        } catch (failure: Exception) {
            assertTrue(FrameJobRunner.finishIfTimedOut(failure) {
                assertFalse(signal.task.isComplete)
                generation.invalidate()
                finishes++
            })
        } finally {
            pool.releaseWhenIdle(capture, engine, slot::release)
        }
        assertEquals(1, finishes)
        assertFalse(generation.active)
        assertFalse(slot.tryAcquire())
        pool.discard()
        signal.setResult(emptyList())
        assertEquals(1, slot.availablePermits())
    }

    @Test fun retryOnNonemptyGarbageWeakOrBadGeometry() {
        for (bad in listOf(good.copy(text = "abcde"), good.copy(text = "abcdeは"),
            good.copy(confidence = .49f), good.copy(confidence = 0f), good.copy(height = 11),
            good.copy(height = 61), good.copy(x = 300), good.copy(text = "はっ…", confidence = .65f))) {
            val calls = mutableListOf<Boolean>()
            val result = chooseSubtitle(true, view, { true }) { invert ->
                calls.add(invert)
                listOf(if (invert) bad else good)
            }
            assertEquals(listOf(true, false), calls)
            assertEquals(good, result.lines.single())
            assertFalse(result.inverted)
        }
    }

    @Test fun onePassOnUsableInkSceneryOrCancelledTicket() {
        for ((dark, valid, line) in listOf(Triple(true, true, good),
            Triple(false, true, good.copy(text = "noise")), Triple(true, false, good.copy(height = 9)))) {
            var count = 0
            val result = chooseSubtitle(dark, view, { valid }) { invert ->
                assertEquals(dark, invert)
                count++
                listOf(line)
            }
            assertEquals(1, count)
            assertEquals(line, result.lines.single())
        }
    }

    @Test fun retainWeakJapaneseOverEmptyLatinOrWeakerRetry() {
        val weak = good.copy(confidence = .41f)
        for (retry in listOf(emptyList(), listOf(good.copy(text = "english")), listOf(good.copy(confidence = .28f)))) {
            val result = chooseSubtitle(true, view, { true }) { if (it) listOf(weak) else retry }
            assertTrue(result.inverted)
            assertEquals(weak, result.lines.single())
        }
    }

    @Test fun measuredOpeningBoxesRestoreToNativeCoordinates() {
        for ((left, width, box) in listOf(
            Triple(616, 313, Box(656, 661, 233, 23)),
            Triple(653, 236, Box(693, 660, 156, 24)),
            Triple(455, 625, Box(495, 660, 546, 24)))) {
            val crop = SubtitleCrop(Box(left, strip.y, width, strip.h), true)
            val line = good.copy(x = 80, y = crop.top + (box.y - strip.y) * 2,
                width = box.w * 2, height = box.h * 2)
            val restored = requireNotNull(crop.restore(line))
            assertEquals(box, Box(restored.x, restored.y, restored.width, restored.height))
            assertEquals(4, SubtitlePass(true, listOf(restored), view).quality)
        }
    }

    @Test fun diagnosticsExposeGeometryAndCountsOnly() {
        val messages = mutableListOf<String>()
        val trace = CaptureTrace { messages.add(it) }
        val chosen = SubtitlePass(true, listOf(good.copy(text = "𠮷野へ", confidence = .37f)), view)
        trace.result(8, 1, 0, 800, chosen, replace = true, captions = 1)
        assertEquals("ticket=8 pass=inverted lines=1 best=(693,660,156,24 conf=0.37 jp=true chars=3) " +
            "requests=0 replace=true captions=1", messages.single())
        trace.result(9, 0, 0, 1200, SubtitlePass(false, emptyList(), view))
        assertTrue(messages.last().contains("pass=normal lines=0 best=none requests=0"))
    }

    @Test fun cropTrimsBlackColumnsAndRestoresOddEdgesOutwards() {
        val pixels = IntArray(strip.w * strip.h) { black }
        for (y in 35..56) for (x in 473..705 step 2) pixels[y * strip.w + x] = pink
        val crop = SubtitleCrop.measure(strip, pixels)
        assertTrue(crop.dark)
        assertEquals(Box(616, 626, 313, 80), crop.source)
        assertEquals(626, crop.width)
        assertEquals(256, crop.height)
        val line = Line("はっ…", 81, crop.top + 71, 465, 43, .92f)
        assertEquals(Line("はっ…", 656, 661, 233, 22, .92f), crop.restore(line))
        assertNull(crop.restore(line.copy(y = 0, height = crop.top)))
        assertNull(crop.restore(line.copy(y = crop.top + 160)))
        assertEquals(Line("はっ…", 616, 626, 313, 80, .92f),
            crop.restore(line.copy(x = 0, y = 1, width = crop.width, height = crop.height - 2)))
    }

    @Test fun emptyOrScenicStripKeepsOriginalExtentWithoutContrastRetry() {
        for (color in listOf(black, pink)) {
            val crop = SubtitleCrop.measure(strip, IntArray(strip.w * strip.h) { color })
            assertFalse(crop.dark)
            assertEquals(strip, crop.source)
            assertEquals(strip.w * 2, crop.width)
            assertTrue(crop.height * 5 >= crop.width)
        }
        val small = SubtitleCrop(Box(137, 470, 884, 59), true)
        assertEquals(Line("ずっと…", 542, 495, 74, 17),
            small.restore(Line("ずっと…", 810, small.top + 50, 148, 34)))
    }

    @Test fun measuredPillEnhancesDenseInkAndErasesTheWholeSourceLine() {
        for (box in listOf(Box(532, 471, 93, 33), Box(553, 628, 437, 44))) {
            val pixels = IntArray(box.w * box.h) { if (it % 5 == 0) -1 else 0xff222222.toInt() }
            assertFalse(SubtitleCrop.measure(box, pixels).dark)
            val crop = SubtitleCrop.measure(box, pixels, pill = true)
            assertTrue(crop.dark)
            assertEquals(box, crop.source)
            assertEquals(2 * box.w, crop.width)
            val restored = requireNotNull(crop.restore(Line("ひどい…", 20, crop.top + 16, 148, 32)))
            assertEquals(Line("ひどい…", box.x + 10, box.y + 8, 74, 16), restored)
            val data = JSONArray("""[{"text":{"target":"너무해…"},"placement":[1,2,3,4],
                "erase":[1,2,3,4],"lines":[[${restored.x},${restored.y},74,16]],"ruby":[]}]""")
            val caption = readCaptions(data, 1544, 720, true, true, box, { _, _ -> error("video flank") },
                subtitlePill = true) { patch, bg ->
                assertEquals(box, patch)
                for (source in listOf(0, 32, 180, 255)) {
                    val paint = compensatedColor(bg, source) and 255
                    assertEquals(54f, paint * OVERLAY_ALPHA + source * (1 - OVERLAY_ALPHA), 1f)
                }
                null
            }.single()
            assertEquals(box, caption.placement)
            assertEquals(0xff363636.toInt(), caption.background)
        }
    }

    @Test fun readCaptionsUsesSourceLinesAndBlackErasePatchInsideStrip() {
        val data = JSONArray("""[{"text":{"target":"서둘러야 해…"},"placement":[1,2,3,4],
            "erase":[1,2,3,4],"lines":[[693,660,156,23]],"ruby":[]}]""")
        var patch: Box? = null
        fun read() = readCaptions(data, 1544, 720, true, true, strip,
            { x, y -> if (x in 693..848 && y in 660..682) pink else black }) { box, bg ->
            patch = box
            assertEquals(moviePlate, bg)
            for (source in listOf(0, 128, 255)) {
                val paint = compensatedColor(bg, source) and 255
                assertEquals(54f, paint * OVERLAY_ALPHA + source * (1 - OVERLAY_ALPHA), 1f)
            }
            null
        }
        val caption = read().single()
        assertEquals("서둘러야 해…", caption.text)
        assertEquals(Box(690, 659, 162, 25), caption.placement)
        assertEquals(caption.placement, patch)
        assertEquals(moviePlate, caption.background)
        data.getJSONObject(0).put("lines", JSONArray("[[693,626,156,23]]"))
        assertEquals(strip.y, read().single().placement.y)
        data.getJSONObject(0).put("lines", JSONArray())
        assertTrue(read().isEmpty())
    }

    @Test fun finalPopupFrameGetsBoundedRechecksEvenIfItArrivedDuringOcr() {
        val cadence = LiveCadence(Mode.AUTO)
        assertTrue(cadence.shouldIngest(false, 0, false))
        assertFalse(cadence.shouldIngest(false, 1, false))
        assertTrue(cadence.shouldIngest(true, 1, false))
        repeat(2) { assertTrue(cadence.shouldIngest(false, 1, false)) }
        assertFalse(cadence.shouldIngest(false, 1, false))
        cadence.published()
        repeat(2) { assertTrue(cadence.shouldIngest(false, 1, false)) }
        repeat(10) { assertFalse(cadence.shouldIngest(false, 1, false)) }
        assertTrue(cadence.shouldIngest(false, 1, true))
        cadence.observe(Decision(2, false, emptyList(), false, strip), 300)
        assertTrue(cadence.shouldIngest(false, 2, false))
        assertEquals(160L, cadence.delay(0, 300))
        assertEquals(400L, cadence.delay(2, 300))
    }

    @Test fun diagnosticChannelsAreRateLimitedAndSeparate() {
        val lines = mutableListOf<String>()
        val trace = CaptureTrace { lines.add(it) }
        val d = Decision(2, false, emptyList(), false, strip)
        for (now in 0L..200L step 50L) {
            trace.observe(d, now)
            trace.result(2, 1, 1, now)
        }
        assertEquals(listOf("scene=UNKNOWN route=cinema cropKind=SUBTITLE clearReason=none cancelled=0 hudRevision=0",
            "ticket=2 route=cinema crop=1178x80",
            "ticket=2 lines=1 requests=1"), lines)
        val pause = d.copy(ticket = 0, crop = null, cropKind = CropKind.NONE, scene = CoreScene.TRANSITION, clear = true)
        trace.observe(pause, 500)
        trace.observe(pause, 510)
        assertEquals(5, lines.size)
        assertTrue(lines.takeLast(2).all {
            it == "scene=TRANSITION route=pause cropKind=NONE clearReason=transition cancelled=0 hudRevision=0"
        })
    }
}
