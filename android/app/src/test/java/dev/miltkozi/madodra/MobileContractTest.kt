package dev.miltkozi.madodra

import java.nio.ByteBuffer
import java.util.concurrent.CancellationException
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import org.json.JSONArray
import org.junit.Assert.*
import org.junit.Test

class MobileContractTest {
    private val ticket = (1L shl 48) + 7
    private val wire = longArrayOf(4, ticket, 1, 3, 4, 500, 600, 1, 8, 9, 10, 11, 1,
        13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 5, 875, 2, 1, 0, 0, 0, ticket + 1, ticket - 1)

    @Test fun olderV4CanOmitTheDiagnosticSymbol() {
        val optional = OptionalClearReason()
        assertEquals("modal", optional.read { "modal" })
        assertNull(optional.read { throw UnsatisfiedLinkError("nativeClearReason") })
        assertNull(optional.read { error("retried absent diagnostic") })
        assertThrows(IllegalStateException::class.java) { OptionalClearReason().read { error("session") } }
    }

    @Test fun v4MatchesEverySlotAndPreservesWideTicket() {
        assertEquals(Decision(ticket, true, listOf(3, 4, 500, 600), true, Box(8, 9, 10, 11),
            true, Box(13, 14, 15, 16), Box(17, 18, 19, 20), Box(21, 22, 23, 24),
            CoreScene.MENU_POPUP, 875, hudRevision = ticket + 1, cancelledTicket = ticket - 1), decodeDecision(wire, CoreMode.AUTO))
        assertEquals(listOf(0, 1, 2), listOf(CoreMode.STORY.id, CoreMode.UI.id, CoreMode.AUTO.id))
        assertEquals(listOf(1, 2, 3, 4, 5, 6, 7), listOf(CoreScene.STORY, CoreScene.BATTLE_COMMAND,
            CoreScene.BATTLE_ACTION, CoreScene.MAP_EXPLORE, CoreScene.MENU_POPUP,
            CoreScene.TRANSITION, CoreScene.UNKNOWN).map { it.id })
        with(JniSchema) { assertEquals(listOf(0, 1, 2, 3, 4, 5), listOf(X, Y, WIDTH, HEIGHT, CONFIDENCE, BOX_SIZE)) }
    }

    @Test fun malformedWireNeverReachesFrameOrOcr() {
        fun invalid(data: LongArray) {
            assertThrows(CoreProtocolError::class.java) { decodeDecision(data, CoreMode.AUTO) }
        }
        for (size in listOf(0, 1, 24, 27, 28, 29, 32, 33, 35)) invalid(wire.copyOf(size))
        for ((slot, value) in listOf(0 to 2L, 0 to 3L, 33 to -1L, 33 to ticket, 27 to -1L, 27 to 0L, 27 to 3L, 7 to 2L,
            28 to 0L, 28 to 2L, 28 to 3L, 29 to 1L, 30 to 1L, 31 to 2L, 32 to -1L,
            12 to -1L, 5 to 0L, 25 to 0L, 26 to -2L, 10 to Long.MAX_VALUE))
            invalid(wire.clone().apply { this[slot] = value })
        for (score in listOf(Float.NaN, Float.POSITIVE_INFINITY, -0.1f, 1.1f))
            assertThrows(IllegalArgumentException::class.java) { nativeConfidence(score) }
    }

    @Test fun lateMainPublicationCannotRestoreADeletedCaptionOnTheSameTicket() {
        val id = CaptureGeneration()
        id.select(ticket)
        val state = CaptureState()
        var painted = 0
        val committed = id.nextLayer()
        assertTrue(id.selectHud(1, true))
        assertTrue(id.valid(ticket))
        FramePublisher.present(id, ticket, state, false, emptyList(), { painted++ }, { fail() }, committed)
        assertEquals(0, painted)
        assertTrue(id.currentHud(1, true))
        val newer = id.nextLayer()
        assertFalse(id.currentHud(1, true))
        FramePublisher.present(id, ticket, state, false, emptyList(), { painted++ }, { fail() }, newer)
        assertEquals(1, painted)
        assertTrue(id.selectHud(1, false))
        assertFalse(id.currentLayer(newer))
    }

    @Test fun battleHudSurvivesTicketChangesButNeverAClearOrRestart() {
        val id = CaptureGeneration()
        assertTrue(id.selectHud(4, true))
        id.select(7)
        assertTrue(id.currentHud(4, true))
        assertTrue(id.selectHud(5, true))
        assertFalse(id.currentHud(4, true))
        assertFalse(id.selectHud(4, true))
        assertTrue(id.selectHud(5, false))
        assertFalse(id.selectHud(5, true))
        assertTrue(id.selectHud(6, true))
        id.invalidate()
        assertFalse(id.currentHud(6, true))
    }

    @Test fun tinyMlKitInputsClipPaddingBeforeRestoringBattleCoordinates() {
        for ((w, h) in listOf(167 to 26, 17 to 51, 11 to 9, 32 to 32, 320 to 64)) {
            val input = MlKitInput(w, h)
            assertEquals(maxOf(w, 32), input.width)
            assertEquals(maxOf(h, 32), input.height)
            val crop = Box(171, 512, w, h)
            val all = Line("効果", 0, 0, input.width, input.height)
            assertEquals(Line("効果", 171, 512, w, h), listOfNotNull(input.restore(all)).restoreBattle(crop).single())
            val inner = Line("効果", input.left + 2, input.top + 1, w - 4, h - 2, .87f)
            assertEquals(inner.copy(x = 2, y = 1), input.restore(inner))
            if (input.top > 0) assertNull(input.restore(all.copy(height = input.top)))
            if (input.left > 0) assertNull(input.restore(all.copy(width = input.left)))
        }
    }

    @Test fun nativeBattleCropCommitsAndPublishesWithoutAnOcrTicket() {
        val w = 2316
        val h = 1080
        val frame = ByteBuffer.allocateDirect(w * h * 4)
        fun paint(x: Int, y: Int, width: Int, height: Int, rgba: Int) {
            for (j in y until y + height) for (i in x until x + width)
                frame.putInt((w * j + i) * 4, rgba)
        }
        // Stay outside the 31..48 gray rails used by the modal detector.
        paint(0, 0, w, h, 0x181818ff)
        for (y in 150 until 720 step 72) paint(135, y - 20, 70, 48, 0xddddddff.toInt())
        repeat(5) { i ->
            paint(291 + i * 216, 998, 80, 8, 0x55ed88ff)
            for (x in 294 until 470 step 8) paint(x + i * 216, 784, 4, 23, -1)
        }
        MobileCore().use { core ->
            core.configure(CoreMode.AUTO, aspect = 16.0 / 9)
            fun observe(available: Boolean) = core.ingest(frame, w, h, w * 4, 4, available)
            // Stage a fixed effect, then remove only its slot before validation.
            val pending = observe(true)
            val region = requireNotNull(pending.crop)
            core.stageOcr(pending.ticket, listOf(Line("攻撃力UP", 8, 3, 120, 22)).restoreBattle(region))
            assertFalse(observe(false).hudChanged)
            paint(294, 784, 176, 23, 0x181818ff)
            val cancelled = observe(false)
            assertFalse(cancelled.clear || cancelled.hudChanged)
            assertEquals(pending.ticket, cancelled.cancelledTicket)
            assertThrows(StaleTicket::class.java) { core.commit(pending.ticket) }
            assertEquals(0L, observe(false).cancelledTicket)
            for (x in 294 until 470 step 8) paint(x, 784, 4, 23, -1)
            var revision = 0L
            repeat(5) { index ->
                val d = observe(true)
                assertEquals(listOf(0, 0, w, h), d.viewport)
                assertEquals(CropKind.BATTLE, d.cropKind)
                assertEquals(JniSchema.BAND_EFFECT, d.battleBandId)
                assertEquals(d.ticket, d.battleBandRevision)
                val r = requireNotNull(d.crop)
                val lines = listOf(Line("与ダメージ UP", 8, 3, r.w - 16, r.h - 6)).restoreBattle(r)
                assertEquals(r.x + 8, lines.single().x)
                assertEquals(r.y + 3, lines.single().y)
                assertFalse(core.submit(d.ticket, lines).getBoolean("replace"))
                val hit = observe(false)
                assertEquals(0L, hit.ticket)
                assertTrue(hit.hudChanged && hit.hudRevision > revision)
                assertThrows(StaleTicket::class.java) { core.readBattleSnapshot(revision) }
                revision = hit.hudRevision
                val snapshot = core.readBattleSnapshot(revision)
                assertEquals(index + 1, snapshot.length())
                fun captions(hud: Boolean) = readCaptions(snapshot, w, h, true, false, null,
                    { _, _ -> error("unexpected pixel") }, battleHud = hud) { _, _ -> error("unexpected erase") }
                assertTrue(captions(true).all { it.ticker && it.text == "주는 피해 증가" && it.patch == null })
                assertTrue(captions(false).none { it.ticker })
                assertFalse(observe(false).hudChanged)
            }
            // A previously unknown title needs two matching observations.
            // Stage a UI translation while the five effect tags remain visible.
            for (x in 790 until 1525 step 8) paint(x, 174, 4, 38, -1)
            val title = listOf(Line("未知の魔法", 1050, 174, 216, 38))
            val first = observe(true)
            assertEquals(JniSchema.BAND_TITLE, first.battleBandId)
            assertEquals(0, core.submit(first.ticket, title).getJSONArray("requests").length())
            Thread.sleep(110) // native plate confirmation cooldown is 95 ms
            val second = observe(true)
            assertEquals(JniSchema.BAND_TITLE, second.battleBandId)
            assertEquals(1, core.stageOcr(second.ticket, title).getJSONArray("requests").length())
            val held = core.completeUi(second.ticket, emptyList(), UiStatus.PARTIAL, 600L, attempted = false)
            assertEquals(600L, held.getLong("nextDueMs"))
            core.commit(second.ticket)
            Thread.sleep(350)
            assertEquals(0L, observe(true).ticket)
            Thread.sleep(300)
            val retry = observe(true)
            assertEquals(1, core.stageOcr(retry.ticket, title).getJSONArray("requests").length())
            val staged = core.completeUi(retry.ticket, listOf(IndexedReply(0, "미지의 마법".utf8())), UiStatus.COMPLETE)
            assertFalse(staged.getBoolean("replace"))
            assertFalse(observe(false).hudChanged)
            core.commit(retry.ticket)
            val translated = observe(false)
            assertTrue(translated.hudChanged && translated.hudRevision > revision)
            revision = translated.hudRevision
            val combined = core.readBattleSnapshot(revision)
            assertEquals(6, combined.length())
            assertEquals("미지의 마법", combined.getJSONObject(0).getJSONObject("text").getString("target"))
            paint(0, 0, w, h, 0x222222ff)
            assertTrue(observe(false).clear)
            assertThrows(StaleTicket::class.java) { core.readBattleSnapshot(revision) }
        }
    }

    @Test fun movingEnemyPublishesFiveJniRevisionsAfterOneRecognition() {
        val width = 2316
        val height = 1080
        val frame = ByteBuffer.allocateDirect(width * height * 4)
        fun paint(x: Int, y: Int, w: Int, h: Int, color: Int) {
            for (j in y until y + h) for (i in x until x + w) frame.putInt((width * j + i) * 4, color)
        }
        fun badge(x: Int) {
            paint(670, 380, 350, 80, 0x181818ff)
            paint(x - 10, 400, 21, 21, 0x4189ceff)
            paint(x - 2, 400, 5, 21, -1)
            for (dx in 25 until 206 step 8) paint(x + dx, 398, 4, 24, -1)
        }
        paint(0, 0, width, height, 0x181818ff)
        for (y in 150 until 720 step 72) paint(135, y - 20, 70, 48, -1)
        repeat(5) { paint(291 + it * 216, 998, 80, 8, 0x55ed88ff) }
        MobileCore().use { core ->
            core.configure(CoreMode.AUTO, aspect = 16.0 / 9)
            fun poll(free: Boolean) = core.ingest(frame, width, height, width * 4, 4, free)
            badge(706)
            val d = poll(true)
            val crop = requireNotNull(d.crop)
            core.stageOcr(d.ticket, listOf(Line("攻撃力UP", 8, 14, 130, 25)).restoreBattle(crop))
            badge(712)
            assertEquals(0L, poll(false).cancelledTicket)
            core.commit(d.ticket)
            var revision = 0L
            repeat(5) { i ->
                badge(712 + 12 * i)
                val hit = poll(true)
                assertEquals(0L, hit.ticket)
                assertTrue(hit.hudChanged && hit.hudRevision > revision)
                revision = hit.hudRevision
                val rows = core.readBattleSnapshot(revision)
                assertEquals(1, rows.length())
                val row = rows.getJSONObject(0)
                assertEquals(25, row.getInt("inkHeight"))
                assertTrue(row.getBoolean("singleLine"))
                val box = row.getJSONArray("placement")
                assertEquals(crop.x + 8 + 12 * i + 65 + 6, box.getInt(0) + box.getInt(2) / 2)
            }
        }
    }

    @Test fun uiRetirementDoesNotSwitchToBattlePolling() {
        val d = Decision(0, false, emptyList(), true, scene = CoreScene.MENU_POPUP, hudChanged = true)
        assertFalse(d.battle)
    }

    @Test fun ultrawideCapturePreservesBothEdgesAndSharedBoundaries() {
        val transform = CaptureTransform(2316, 1080, 1544, 720)
        for (x in 0 until 1544) {
            val left = (3 * x + 1) / 2
            val right = (3 * (x + 1) + 1) / 2
            assertEquals(Box(left, 0, right - left, 1080), transform.displayBox(Box(x, 0, 1, 720)))
        }
    }

    @Test fun supersessionBetweenScreenCheckAndCommitCannotWrite() {
        val worker = Executors.newSingleThreadExecutor()
        try {
            for (stop in listOf(true, false)) {
                val id = CaptureGeneration().apply { select(ticket) }
                val checking = CountDownLatch(1)
                val release = CountDownLatch(1)
                val result = worker.submit<Boolean> {
                    id.commit(ticket, {
                        checking.countDown()
                        release.await(3, TimeUnit.SECONDS)
                    }) { fail("stale write") }
                }
                assertTrue(checking.await(3, TimeUnit.SECONDS))
                if (stop) id.invalidate() else id.select(ticket + 1)
                release.countDown()
                assertFalse(result.get(3, TimeUnit.SECONDS))
                assertThrows(CancellationException::class.java) { id.withTicket(ticket) { fail("late submit") } }
            }
        } finally { worker.shutdownNow() }
    }

    @Test fun changedOneShotAndParkedModesDiscardPendingJobs() {
        val id = CaptureGeneration().apply { select(ticket) }
        val watch = FrozenWatch(320, 180, emptyList())
        val original = Luma { _, _ -> 12 }
        val next = Luma { _, _ -> 220 }
        assertFalse(id.commit(ticket, { !watch.changed(null, original, next) }) { fail("stale scan") })
        val label = listOf(Line("label", 20, 20, 40, 20))
        val smallChange = Luma { x, y -> if (x in 28..40 && y in 24..36) 220 else 12 }
        assertFalse(watch.changed(null, original, smallChange))
        assertTrue(watch.changedBeforeCommit(label, null, original, smallChange))
        assertTrue(watch.changedBeforeCommit(label, Box(20, 20, 40, 20), original, smallChange))
        var writes = 0
        assertTrue(id.commit(ticket, { !watch.changed(null, original, original) }) { writes++ })
        assertEquals(1, writes)
        for (mode in Mode.entries) {
            var pending = true
            mode.releaseIfParked { pending = false }
            assertEquals(mode != Mode.HIDDEN && mode != Mode.UI_IDLE, pending)
        }
    }

    @Test fun oneShotRejectsOddColumnsAndEvenOneLowContrastPixelInAnOcrLine() {
        val watch = FrozenWatch(320, 180, emptyList())
        val lines = listOf(Line("label", 20, 20, 40, 20))
        val old = Luma { _, _ -> 0 }
        val odd = Luma { x, y -> if (x in 20..59 && x % 2 == 1 && y in 20..39) 255 else 0 }
        assertFalse(watch.changed(null, old, odd))
        assertTrue(watch.changedBeforeCommit(lines, null, old, odd))

        val before = ScanPixels(ByteBuffer.allocate(1280 * 180), 1280, 4)
        val bytes = ByteBuffer.allocate(1928 * 180)
        val after = ScanPixels(bytes, 1928, 6)
        assertFalse(watch.changedBeforeCommit(lines, null, before, after))
        bytes.put(39 * 1928 + 59 * 6, 1)
        assertEquals(before.at(59, 39), after.at(59, 39))
        assertTrue(watch.changedBeforeCommit(lines, null, before, after))
    }

    @Test fun verifierVetoIsNeverTreatedAsAnEmptyReader() {
        val id = CaptureGeneration().apply { select(ticket) }
        assertFalse(id.commit(ticket, { FrameRead.REJECTED.verifyLatest(true) { true } }) { fail() })
        assertTrue(FrameRead.NO_IMAGE.verifyLatest(true) { error("unexpected image") })
        assertFalse(FrameRead.NO_IMAGE.verifyLatest(false) { true })
        assertFalse(FrameRead.FRESH.verifyLatest(true) { false })
    }

    @Test fun recognizerAndDirectInferenceContainLinkageButPropagateVmErrors() {
        var closed = 0
        val pair = OcrSessions({ AutoCloseable {} }, { _, _ -> }) { _, _ -> AutoCloseable { closed++ } }
        val cause = UnsatisfiedLinkError("infer")
        DetectorSessions(pair, OcrAccelerator.CPU, { error("unexpected") }, {}).use { sessions ->
            val failure = assertThrows(OcrInitException::class.java) { sessions.recognize { throw cause } }
            assertSame(cause, failure.cause)
            assertSame(failure, assertThrows(OcrInitException::class.java) {
                sessions.recognize { error("re-entered failed JNI") }
            })
        }
        assertEquals(2, closed)
        assertSame(cause, assertThrows(OcrInitException::class.java) { nativeInference { throw cause } }.cause)
        assertThrows(OutOfMemoryError::class.java) { nativeInference { throw OutOfMemoryError() } }
    }

    @Test fun untranslatedRowClipsPaintWithoutBeingDrawn() {
        val rows = JSONArray("""[{"text":{"target":"ok"},"placement":[20,30,50,20],
            "erase":[20,30,64,20],"lines":[[20,30,50,20]],"ruby":[]},
            {"text":{"target":""},"placement":[72,30,50,20],
            "erase":[72,30,50,20],"lines":[[72,30,50,20]],"ruby":[]}]""")
        val patches = mutableListOf<Box>()
        val result = readCaptions(rows, 320, 180, true, false, null, { _, _ -> 0 }) { r, _ ->
            patches.add(r)
            null
        }
        assertEquals("ok", result.single().text)
        assertTrue(patches.single().right <= 72)
    }

    @Test fun nextJobCanRetainAPreviouslyCommittedLayer() {
        val id = CaptureGeneration()
        id.select(ticket)
        val layer = id.nextLayer()
        var draws = 0
        fun publish() = FramePublisher.present(id, ticket, CaptureState(), false, emptyList(),
            { draws++ }, { fail() }, layer)
        id.select(ticket + 1)
        publish()
        assertEquals(1, draws)
        assertFalse(id.canPresent(ticket, 0))
        id.nextLayer()
        publish()
        assertEquals(1, draws)
        id.invalidate()
        assertFalse(id.canPresent(ticket + 1, layer + 1))
    }

    @Test fun delayedInitializationCannotStartAStoppedOrReplacedSession() {
        val startup = CaptureStartup()
        val stopped = startup.begin()
        startup.stop()
        startup.complete(stopped) { fail() }
        val replaced = startup.begin()
        val current = startup.begin()
        startup.complete(replaced) { fail() }
        assertFalse(startup.ready)
        var starts = 0
        repeat(2) { startup.complete(current) { starts++ } }
        assertEquals(1, starts)
        startup.stop()
        assertFalse(startup.ready)
    }

    @Test fun firstUnchangedDisplayEventPreservesTheScanAndTheProof() {
        val state = CaptureState()
        val safe = SafeArea(10, 0, 30, 1)
        val visible = SafeArea(10, 0, 0, 0)
        state.beginSession(34, true, 2400, 1080, 1, 420, safe, visible)
        val epoch = state.proofEpoch
        state.choose(Mode.SCAN_PENDING)
        assertFalse(state.configurationChanged(2400, 1080, 1, 420, safe, visible))
        assertEquals(epoch, state.proofEpoch)
        assertEquals(Mode.SCAN_PENDING, state.active)
        assertTrue(state.configurationChanged(2400, 1080, 1, 440, safe, visible))
    }
}
