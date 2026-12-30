package dev.miltkozi.madodra

import android.content.Context
import org.json.JSONObject
import java.io.Closeable
import java.nio.ByteBuffer

data class Line(val text: String, val x: Int, val y: Int, val width: Int, val height: Int, val confidence: Float = 1f)
internal fun nativeConfidence(score: Float): Float {
    require(score.isFinite() && score in 0f..1f) { "Invalid OCR confidence" }
    return if (score == 0f) 1f else score
}
enum class CoreMode(val id: Int) { STORY(0), UI(1), AUTO(2) }
data class Decision(val ticket: Long, val clear: Boolean, val viewport: List<Int>, val ui: Boolean,
                    val crop: Box? = null, val subtitlePill: Boolean = false, val secondLine: Box? = null,
                    val firstLine: Box? = null, val dialogue: Box? = null)

internal fun decodeEndpoint(provider: Provider, data: ByteArray): Endpoint {
    val fields = data.strictText().split('\n')
    require(fields.size == 5 && fields[3] in listOf("0", "1"))
    val ep = Endpoint(fields[0], fields[1], fields[2], fields[3] == "1", fields[4])
    if (provider == Provider.PFN_PLAMO) require(ep.needsKey && ep.chat == ep.probe && ep.chat.isNotBlank())
    return ep
}

class MobileCore : Closeable {
    companion object {
        init { System.loadLibrary("madodra_android") }
        fun bundled(context: Context) = context.assets.open("glossaries/madoka_exedra.txt").use { it.readBytes() }
    }

    private var handle = nativeCreate()
    private fun open() = handle.also { check(it != 0L) }

    @Synchronized override fun close() {
        if (handle != 0L) nativeDestroy(handle)
        handle = 0
    }
    @Synchronized fun load(data: ByteArray) = nativeLoadGlossary(open(), data)
    @Synchronized fun configure(mode: CoreMode, safe: SafeArea = SafeArea(), aspect: Double = 0.0,
                                hybridMask: Box? = null) =
        nativeSetViewport(open(), mode.id, safe.left, safe.top, safe.right, safe.bottom, aspect,
            hybridMask?.x ?: 0, hybridMask?.y ?: 0, hybridMask?.w ?: 0, hybridMask?.h ?: 0)

    @Synchronized fun ingest(buffer: ByteBuffer, w: Int, h: Int, rowStride: Int, pixelStride: Int,
                             ocrAvailable: Boolean = true): Decision {
        // JNI reads the direct buffer's address and capacity. The retained plane
        // already spans the entire buffer, including on repeated debounce polls.
        val input = if (buffer.remaining() == buffer.capacity()) buffer else buffer.slice()
        val d = nativeIngestFrameRgba(open(), input, w, h, rowStride, pixelStride, ocrAvailable)
        fun box(i: Int) = if (d[i + 2] > 0)
            Box(d[i].toInt(), d[i + 1].toInt(), d[i + 2].toInt(), d[i + 3].toInt()) else null
        return Decision(d[0], d[1] != 0L, List(4) { d[it + 2].toInt() }, d[6] != 0L,
            box(7), d[11] != 0L, box(12), box(16), box(20))
    }

    @Synchronized fun submit(id: Long, lines: List<Line>): JSONObject {
        require(lines.size <= 4096)
        val bounds = FloatArray(lines.size * 5)
        val labels = Array(lines.size) { i ->
            val line = lines[i]
            bounds[i * 5] = line.x.toFloat()
            bounds[i * 5 + 1] = line.y.toFloat()
            bounds[i * 5 + 2] = line.width.toFloat()
            bounds[i * 5 + 3] = line.height.toFloat()
            // ML Kit uses zero for unavailable confidence. Preserve the raw
            // score for pass selection and diagnostics until the JNI boundary.
            bounds[i * 5 + 4] = nativeConfidence(line.confidence)
            line.text.utf8()
        }
        return JSONObject(nativeSubmitOcr(open(), id, labels, bounds).strictText())
    }
    fun complete(id: Long, answers: List<String>) =
        complete(id, Replies().apply { answers.forEach(::add) })
    @Synchronized internal fun complete(id: Long, answers: Replies) =
        JSONObject(nativeSubmitTranslations(open(), id, answers.array()).strictText())
    fun validate(config: Configuration): Endpoint = decodeEndpoint(config.provider,
        nativeValidateEndpoint(config.provider.key.utf8(), config.url.utf8(), config.region.utf8()))
    @Synchronized fun reset(ticket: Long = 0) = nativeReset(open(), ticket)
    @Synchronized fun clearCache() = nativeClearCache(open())
    fun selfTest(data: ByteArray) = nativeSelfTest(data)

    private external fun nativeCreate(): Long
    private external fun nativeDestroy(h: Long)
    private external fun nativeLoadGlossary(h: Long, data: ByteArray)
    private external fun nativeSetViewport(h: Long, mode: Int, l: Int, t: Int, r: Int, b: Int, aspect: Double,
                                           maskX: Int, maskY: Int, maskW: Int, maskH: Int)
    private external fun nativeIngestFrameRgba(h: Long, plane: ByteBuffer, w: Int, height: Int, row: Int,
                                              pixel: Int, ocrAvailable: Boolean): LongArray
    private external fun nativeSubmitOcr(h: Long, id: Long, labels: Array<ByteArray>, bounds: FloatArray): ByteArray
    private external fun nativeSubmitTranslations(h: Long, id: Long, answers: Array<ByteArray>): ByteArray
    private external fun nativeValidateEndpoint(key: ByteArray, url: ByteArray, region: ByteArray): ByteArray
    private external fun nativeReset(h: Long, ticket: Long)
    private external fun nativeClearCache(h: Long)
    private external fun nativeSelfTest(data: ByteArray): Int
}
