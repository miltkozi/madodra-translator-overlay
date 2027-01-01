package dev.miltkozi.madodra

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.io.Closeable
import java.nio.ByteBuffer

data class Line(val text: String, val x: Int, val y: Int, val width: Int, val height: Int, val confidence: Float = 1f)
internal fun nativeConfidence(score: Float): Float {
    require(score.isFinite() && score in 0f..1f) { "Invalid OCR confidence" }
    return if (score == 0f) 1f else score
}
internal class StaleTicket(message: String) : IllegalArgumentException(message)
internal class InvalidCoreInput(message: String) : IllegalArgumentException(message)
internal class CoreProtocolError(message: String) : IllegalArgumentException(message)
internal class CoreInternalError(message: String) : IllegalStateException(message)

enum class CoreMode(val id: Int) {
    STORY(JniSchema.MODE_STORY), UI(JniSchema.MODE_UI), AUTO(JniSchema.MODE_AUTO)
}
enum class CoreScene(val id: Int) {
    STORY(JniSchema.STORY), BATTLE_COMMAND(JniSchema.BATTLE_COMMAND), BATTLE_ACTION(JniSchema.BATTLE_ACTION),
    MAP_EXPLORE(JniSchema.MAP_EXPLORE), MENU_POPUP(JniSchema.MENU_POPUP), TRANSITION(JniSchema.TRANSITION),
    UNKNOWN(JniSchema.UNKNOWN)
}
enum class CropKind(val id: Int) {
    NONE(JniSchema.CROP_NONE), SUBTITLE(JniSchema.CROP_SUBTITLE), BATTLE(JniSchema.CROP_BATTLE)
}
data class Decision(val ticket: Long, val clear: Boolean, val viewport: List<Int>, val ui: Boolean,
                    val crop: Box? = null, val subtitlePill: Boolean = false, val secondLine: Box? = null,
                    val firstLine: Box? = null, val dialogue: Box? = null, val scene: CoreScene = CoreScene.UNKNOWN,
                    val nextDueMs: Long = -1,
                    val cropKind: CropKind = if (crop == null) CropKind.NONE else CropKind.SUBTITLE,
                    val battleBandId: Int = 0, val battleBandRevision: Long = 0,
                    val hudChanged: Boolean = false, val hudRevision: Long = 0, val cancelledTicket: Long = 0,
                    val clearReason: String? = null, val reuseUi: Boolean = false) {
    val battle get() = scene == CoreScene.BATTLE_COMMAND || scene == CoreScene.BATTLE_ACTION ||
        cropKind == CropKind.BATTLE
}

internal fun decodeDecision(d: LongArray, mode: CoreMode): Decision = with(JniSchema) {
    fun expect(ok: Boolean) { if (!ok) throw CoreProtocolError("Invalid frame schema") }
    expect(d.size == LENGTH && d[HEADER] == VERSION.toLong())
    expect(d[MODE] == mode.id.toLong() && d[NEXT_DUE_MS] >= -1 && d[TICKET] >= 0)
    val scene = CoreScene.entries.firstOrNull { it.id.toLong() == d[SCENE] }
        ?: throw CoreProtocolError("Unknown scene")
    fun flag(i: Int) = d[i].also { expect(it in 0L..1L) } == 1L
    fun coord(i: Int) = d[i].also { expect(it in 0..Int.MAX_VALUE.toLong()) }.toInt()
    fun box(i: Int): Box? {
        val r = Box(coord(i + X), coord(i + Y), coord(i + WIDTH), coord(i + HEIGHT))
        if (r == Box(0, 0, 0, 0)) return null
        expect(r.w > 0 && r.h > 0 && r.right > 0 && r.bottom > 0)
        return r
    }
    val view = box(VIEWPORT) ?: throw CoreProtocolError("Missing viewport")
    val crop = box(CROP)
    val kind = CropKind.entries.firstOrNull { it.id.toLong() == d[CROP_KIND] }
        ?: throw CoreProtocolError("Unknown crop")
    expect((crop == null) == (kind == CropKind.NONE))
    val band = coord(BATTLE_BAND_ID)
    val retired = d[CANCELLED_TICKET]
    expect(retired >= 0 && (retired == 0L || mode == CoreMode.AUTO && (d[TICKET] == 0L || retired < d[TICKET])))
    val changed = flag(HUD_CHANGED)
    expect(d[HUD_REVISION] >= 0 && (!changed || (mode == CoreMode.AUTO && flag(UI) && d[HUD_REVISION] > 0)))
    if (kind == CropKind.BATTLE) {
        expect(mode == CoreMode.AUTO && flag(UI) && !flag(PILL) && band in BAND_TITLE..BAND_EFFECT &&
            d[TICKET] > 0 && d[BATTLE_BAND_REVISION] == d[TICKET] &&
            (scene == CoreScene.BATTLE_COMMAND || scene == CoreScene.BATTLE_ACTION))
    } else expect(band == BAND_NONE && d[BATTLE_BAND_REVISION] == 0L)
    Decision(d[TICKET], flag(CLEAR), listOf(view.x, view.y, view.w, view.h), flag(UI),
        crop, flag(PILL), box(SECOND_LINE), box(FIRST_LINE), box(DIALOGUE), scene, d[NEXT_DUE_MS],
        kind, band, d[BATTLE_BAND_REVISION], changed, d[HUD_REVISION], retired)
}

internal fun decodeEndpoint(provider: Provider, data: ByteArray): Endpoint {
    val fields = data.strictText().split('\n')
    require(fields.size == 5 && fields[3] in listOf("0", "1"))
    val ep = Endpoint(fields[0], fields[1], fields[2], fields[3] == "1", fields[4])
    if (provider == Provider.PFN_PLAMO) require(ep.needsKey && ep.chat == ep.probe && ep.chat.isNotBlank())
    return ep
}

internal data class ProviderRequest(val method: String, val path: String, val type: String,
                                    val fallbackOn404: Boolean, val body: ByteArray)

internal fun decodeRequest(data: ByteArray): ProviderRequest {
    val fields = data.strictText().split('\n', limit = 6)
    if (fields.first() != "0") throw TranslationError(decodeFailure(fields.first().toInt()))
    require(fields.size == 6 && fields[1] in listOf("GET", "POST") && fields[2].startsWith("/") &&
        fields[4] in listOf("0", "1"))
    val post = fields[1] == "POST"
    require(post == fields[3].isNotEmpty() && post == fields[5].isNotEmpty())
    return ProviderRequest(fields[1], fields[2], fields[3], fields[4] == "1", fields[5].utf8())
}

// Diagnostic extensions are optional on v4. Keep required JNI failures fatal.
internal class OptionalClearReason {
    private var available = true
    fun read(fetch: () -> String): String? {
        if (!available) return null
        return try { fetch() } catch (_: UnsatisfiedLinkError) {
            available = false
            null
        }
    }
}

class MobileCore : Closeable {
    private val diagnostic = OptionalClearReason()
    private var retryExtension = true
    companion object {
        init { System.loadLibrary("madodra_android") }
        // Stateless calls use standard UTF-8, independent of the frame session and its lock.
        private fun Endpoint.routes() = arrayOf(chat.utf8(), probe.utf8(), models.utf8())
        internal fun translation(config: Configuration, ep: Endpoint, task: JSONObject) =
            decodeRequest(nativeTranslationV1(config.provider.key.utf8(), ep.routes(), config.model.utf8(),
                task.toString().utf8()))
        internal fun probe(config: Configuration, ep: Endpoint, fallback: Boolean) =
            decodeRequest(nativeProbeV1(config.provider.key.utf8(), ep.routes(), config.model.utf8(), fallback))
        internal fun parse(provider: Provider, ep: Endpoint, body: ByteArray,
                           probe: Boolean = false, fallback: Boolean = false) =
            nativeParseV1(provider.key.utf8(), ep.routes(), body, probe, fallback)
        internal fun usesDetail(provider: Provider, status: Int) = nativeUsesDetailV1(provider.key.utf8(), status)
        internal fun classify(provider: Provider, status: Int, detail: ByteArray) =
            decodeFailure(nativeClassifyV1(provider.key.utf8(), status, detail))

        @JvmStatic private external fun nativeTranslationV1(key: ByteArray, paths: Array<ByteArray>,
                                                            model: ByteArray, task: ByteArray): ByteArray
        @JvmStatic private external fun nativeProbeV1(key: ByteArray, paths: Array<ByteArray>,
                                                      model: ByteArray, fallback: Boolean): ByteArray
        @JvmStatic private external fun nativeParseV1(key: ByteArray, paths: Array<ByteArray>, body: ByteArray,
                                                      probe: Boolean, fallback: Boolean): ByteArray
        @JvmStatic private external fun nativeUsesDetailV1(key: ByteArray, status: Int): Boolean
        @JvmStatic private external fun nativeClassifyV1(key: ByteArray, status: Int, detail: ByteArray): Int

        fun bundled(context: Context) = context.assets.open("glossaries/madoka_exedra.txt").use { it.readBytes() }
    }

    private val fields = LongArray(JniSchema.LENGTH).apply { this[JniSchema.HEADER] = JniSchema.VERSION.toLong() }
    private var mode = CoreMode.STORY
    private var handle = nativeCreateV4(JniSchema.VERSION, JniSchema.LENGTH)
    private var battleTicket = 0L
    private fun open() = handle.also { check(it != 0L) }

    @Synchronized override fun close() {
        if (handle != 0L) nativeDestroy(handle)
        handle = 0
    }
    @Synchronized fun load(data: ByteArray) = nativeLoadGlossary(open(), data)
    @Synchronized fun configure(mode: CoreMode, safe: SafeArea = SafeArea(), aspect: Double = 0.0,
                                hybridMask: Box? = null) {
        require(aspect.isFinite() && aspect >= 0)
        nativeSetViewport(open(), mode.id, safe.left, safe.top, safe.right, safe.bottom, aspect,
            hybridMask?.x ?: 0, hybridMask?.y ?: 0, hybridMask?.w ?: 0, hybridMask?.h ?: 0)
        this.mode = mode
    }

    @Synchronized fun ingest(buffer: ByteBuffer, w: Int, h: Int, rowStride: Int, pixelStride: Int,
                             ocrAvailable: Boolean = true): Decision {
        // JNI reads the direct buffer's address and capacity. The retained plane
        // already spans the entire buffer, including on repeated debounce polls.
        val input = if (buffer.remaining() == buffer.capacity()) buffer else buffer.slice()
        nativeIngestFrameRgbaV4(open(), input, w, h, rowStride, pixelStride, ocrAvailable, fields)
        var decision = decodeDecision(fields, mode)
        if (retryExtension && decision.ui && !decision.battle && decision.ticket != 0L) {
            try {
                if (nativeReuseUi(open(), decision.ticket)) decision = decision.copy(reuseUi = true)
            } catch (_: UnsatisfiedLinkError) { retryExtension = false }
        }
        return (if (decision.clear) decision.copy(clearReason = diagnostic.read { nativeClearReason(open()) }) else decision).also {
            if (it.clear || it.ticket != 0L || it.cancelledTicket == battleTicket) battleTicket = it.battleBandRevision
        }
    }

    @Synchronized fun readBattleSnapshot(expectedRevision: Long): JSONArray =
        JSONObject(nativeReadBattleSnapshot(open(), expectedRevision).strictText()).getJSONArray("captions")

    // Standalone callers own a synchronous capture. The pipeline explicitly stages
    // both cached OCR hits and HTTP replies until the projection queue validates them.
    @Synchronized fun submit(id: Long, lines: List<Line>) = stageOcr(id, lines).also {
        if (it.getBoolean("replace") || (battleTicket == id && it.getJSONArray("requests").length() == 0)) commit(id)
    }

    @Synchronized internal fun stageOcr(id: Long, lines: List<Line>): JSONObject {
        require(lines.size <= 4096)
        val bounds = FloatArray(lines.size * JniSchema.BOX_SIZE)
        val labels = Array(lines.size) { i ->
            val line = lines[i]
            bounds[i * JniSchema.BOX_SIZE + JniSchema.X] = line.x.toFloat()
            bounds[i * JniSchema.BOX_SIZE + JniSchema.Y] = line.y.toFloat()
            bounds[i * JniSchema.BOX_SIZE + JniSchema.WIDTH] = line.width.toFloat()
            bounds[i * JniSchema.BOX_SIZE + JniSchema.HEIGHT] = line.height.toFloat()
            // ML Kit uses zero for unavailable confidence. Preserve the raw
            // score for pass selection and diagnostics until the JNI boundary.
            bounds[i * JniSchema.BOX_SIZE + JniSchema.CONFIDENCE] = nativeConfidence(line.confidence)
            line.text.utf8()
        }
        return JSONObject(nativeSubmitOcr(open(), id, labels, bounds).strictText())
    }
    @Synchronized fun complete(id: Long, answers: List<String>) =
        stageStory(id, Replies().apply { answers.forEach(::add) }).also { commit(id) }
    @Synchronized internal fun stageStory(id: Long, answers: Replies) =
        JSONObject(nativeSubmitTranslations(open(), id, answers.array()).strictText())
    @Synchronized internal fun completeUi(id: Long, answers: List<IndexedReply>, status: UiStatus,
                                         retryDelay: Long? = null, attempted: Boolean = true): JSONObject {
        if (retryDelay != null && status == UiStatus.PARTIAL && mode == CoreMode.AUTO) {
            if (battleTicket == id) {
                try { nativeSetBattleRetry(open(), id, retryDelay, attempted) }
                catch (_: UnsatisfiedLinkError) { /* Legacy v4 plate cadence. */ }
            } else if (retryExtension) {
                try { nativeSetUiRetry(open(), id, retryDelay) }
                catch (_: UnsatisfiedLinkError) { retryExtension = false }
            }
        }
        return JSONObject(nativeCompleteUi(open(), id, answers.map { it.index }.toIntArray(),
            answers.map { it.bytes }.toTypedArray(), status.id).strictText())
    }
    @Synchronized internal fun cacheCancelledUi(ticket: Long, answers: List<IndexedReply>) {
        try {
            nativeCacheCancelledUi(open(), ticket, answers.map { it.index }.toIntArray(),
                answers.map { it.bytes }.toTypedArray())
        } catch (_: UnsatisfiedLinkError) { /* Older v4 cores discard retired replies. */ }
    }

    @Synchronized internal fun deferOcr(ticket: Long, delayMs: Long): Boolean = try {
        nativeDeferOcr(open(), ticket, delayMs)
        true
    } catch (_: UnsatisfiedLinkError) { false }

    @Synchronized internal fun commit(ticket: Long) = nativeCommit(open(), ticket)
    @Synchronized internal fun resetCapture() = nativeResetCapture(open())
    fun validate(config: Configuration): Endpoint {
        if (config.provider == Provider.ON_DEVICE) {
            require(config.url.isEmpty() && config.region.isEmpty() && config.model.isEmpty())
            // Local operations have no network origin or credentials.
            return Endpoint("", "/translate", "/benchmark", false)
        }
        return decodeEndpoint(config.provider,
            nativeValidateEndpoint(config.provider.key.utf8(), config.url.utf8(), config.region.utf8()))
    }
    @Synchronized fun reset(ticket: Long = 0) = nativeReset(open(), ticket)
    @Synchronized fun clearCache() = nativeClearCache(open())
    @Synchronized fun selfTest(data: ByteArray): Int {
        // Exercise the real JNI boundary in the bundled device self-test. A
        // zero ticket can never own a job. Bad geometry fails before lookup.
        val h = open()
        try {
            nativeSubmitOcr(h, 0, emptyArray(), FloatArray(0))
            error("Accepted stale ticket")
        } catch (_: StaleTicket) { /* expected */ }
        try {
            nativeSubmitOcr(h, 0, emptyArray(), FloatArray(1))
            error("Accepted invalid geometry")
        } catch (_: InvalidCoreInput) { /* expected */ }
        return nativeSelfTest(data)
    }

    private external fun nativeCreateV4(version: Int, count: Int): Long
    private external fun nativeDestroy(h: Long)
    private external fun nativeLoadGlossary(h: Long, data: ByteArray)
    private external fun nativeSetViewport(h: Long, mode: Int, l: Int, t: Int, r: Int, b: Int, aspect: Double,
                                           maskX: Int, maskY: Int, maskW: Int, maskH: Int)
    private external fun nativeReuseUi(h: Long, ticket: Long): Boolean
    private external fun nativeDeferOcr(h: Long, ticket: Long, delayMs: Long)
    private external fun nativeSetBattleRetry(h: Long, ticket: Long, delayMs: Long, attempted: Boolean)
    private external fun nativeSetUiRetry(h: Long, ticket: Long, delayMs: Long)
    private external fun nativeClearReason(h: Long): String
    private external fun nativeReadBattleSnapshot(h: Long, expectedRevision: Long): ByteArray
    private external fun nativeIngestFrameRgbaV4(h: Long, plane: ByteBuffer, w: Int, height: Int, row: Int,
                                              pixel: Int, ocrAvailable: Boolean, fields: LongArray)
    private external fun nativeSubmitOcr(h: Long, id: Long, labels: Array<ByteArray>, bounds: FloatArray): ByteArray
    private external fun nativeSubmitTranslations(h: Long, id: Long, answers: Array<ByteArray>): ByteArray
    private external fun nativeCompleteUi(h: Long, id: Long, indices: IntArray, answers: Array<ByteArray>,
                                         status: Int): ByteArray
    private external fun nativeCacheCancelledUi(h: Long, id: Long, indices: IntArray, answers: Array<ByteArray>)
    private external fun nativeCommit(h: Long, id: Long)
    private external fun nativeResetCapture(h: Long)
    private external fun nativeValidateEndpoint(key: ByteArray, url: ByteArray, region: ByteArray): ByteArray
    private external fun nativeReset(h: Long, ticket: Long)
    private external fun nativeClearCache(h: Long)
    private external fun nativeSelfTest(data: ByteArray): Int
}
