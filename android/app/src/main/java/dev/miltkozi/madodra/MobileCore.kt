package dev.miltkozi.madodra

import android.content.Context
import org.json.JSONObject
import java.io.Closeable
import java.nio.ByteBuffer

data class Line(val text: String, val x: Int, val y: Int, val width: Int, val height: Int, val confidence: Float = 1f)
data class Decision(val ticket: Long, val clear: Boolean, val viewport: List<Int>)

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
    @Synchronized fun configure(ui: Boolean, safe: SafeArea = SafeArea(), aspect: Double = 0.0) =
        nativeSetViewport(open(), ui, safe.left, safe.top, safe.right, safe.bottom, aspect)

    @Synchronized fun ingest(buffer: ByteBuffer, w: Int, h: Int, rowStride: Int, pixelStride: Int): Decision {
        val d = nativeIngestFrameRgba(open(), buffer.slice(), w, h, rowStride, pixelStride)
        return Decision(d[0], d[1] != 0L, d.drop(2).map(Long::toInt))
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
            bounds[i * 5 + 4] = line.confidence
            line.text.utf8()
        }
        return JSONObject(nativeSubmitOcr(open(), id, labels, bounds).strictText())
    }
    fun complete(id: Long, answers: List<String>) =
        complete(id, Replies().apply { answers.forEach(::add) })
    @Synchronized internal fun complete(id: Long, answers: Replies) =
        JSONObject(nativeSubmitTranslations(open(), id, answers.array()).strictText())
    fun validate(config: Configuration): Endpoint {
        val fields = nativeValidateEndpoint(config.provider.key.utf8(), config.url.utf8(), config.region.utf8())
            .strictText().split('\n')
        return Endpoint(fields[0], fields[1], fields[2], fields[3] == "1", fields[4])
    }
    @Synchronized fun reset(ticket: Long = 0) = nativeReset(open(), ticket)
    @Synchronized fun clearCache() = nativeClearCache(open())
    fun selfTest(data: ByteArray) = nativeSelfTest(data)

    private external fun nativeCreate(): Long
    private external fun nativeDestroy(h: Long)
    private external fun nativeLoadGlossary(h: Long, data: ByteArray)
    private external fun nativeSetViewport(h: Long, ui: Boolean, l: Int, t: Int, r: Int, b: Int, aspect: Double)
    private external fun nativeIngestFrameRgba(h: Long, plane: ByteBuffer, w: Int, height: Int, row: Int, pixel: Int): LongArray
    private external fun nativeSubmitOcr(h: Long, id: Long, labels: Array<ByteArray>, bounds: FloatArray): ByteArray
    private external fun nativeSubmitTranslations(h: Long, id: Long, answers: Array<ByteArray>): ByteArray
    private external fun nativeValidateEndpoint(key: ByteArray, url: ByteArray, region: ByteArray): ByteArray
    private external fun nativeReset(h: Long, ticket: Long)
    private external fun nativeClearCache(h: Long)
    private external fun nativeSelfTest(data: ByteArray): Int
}
