package dev.miltkozi.madodra

import java.nio.ByteBuffer
import java.nio.CharBuffer

internal class PlamoResult(
    val bytes: ByteArray, val backendLabel: String,
    val loadMs: Long, val prefillMs: Long, val decodeMs: Long,
    val promptTokens: Int, val generatedTokens: Int,
    val cancelled: Boolean, val error: String
) {
    val text by lazy {
        // At the generation limit the final code point may span another token.
        // Keep strict validation of the entire complete prefix.
        val chars = CharBuffer.allocate(bytes.size)
        val status = Charsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(bytes), chars, false)
        if (status.isError) status.throwException()
        chars.flip()
        chars.toString().also { require('\u0000' !in it) }.substringBefore("<|plamo:").trim()
    }
}

internal object OnDevicePlamoNative {
    init { System.loadLibrary("madodra_android") }
    @JvmStatic external fun run(dir: ByteArray, model: ByteArray, automatic: Boolean, prompt: ByteArray,
                                maxTokens: Int): PlamoResult
    @JvmStatic external fun resetCancellation()
    @JvmStatic external fun cancel()
    @JvmStatic external fun unload()
}
