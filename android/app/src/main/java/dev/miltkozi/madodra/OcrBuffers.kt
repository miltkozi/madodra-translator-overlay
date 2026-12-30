package dev.miltkozi.madodra

import android.graphics.Bitmap
import androidx.core.graphics.createBitmap

// One owner at a time. The projection thread borrows before submission, while
// ML Kit can return the image on its completion thread even after worker drain.
internal class ImagePool<T : Any>(
    private val create: (Int, Int) -> T,
    private val recycle: (T) -> Unit
) {
    private var image: T? = null
    private var width = 0
    private var height = 0
    private var borrowed = false
    private var discardOnReturn = false

    @Synchronized fun acquire(w: Int, h: Int): T {
        check(!borrowed)
        if (w != width || h != height) discard()
        val result = image ?: create(w, h).also {
            width = w
            height = h
            image = it
        }
        borrowed = true
        return result
    }

    inline fun acquire(w: Int, h: Int, fill: (T) -> Unit): T {
        val result = acquire(w, h)
        try {
            fill(result)
            return result
        } catch (failure: Throwable) {
            release(result)
            throw failure
        }
    }

    @Synchronized fun release(value: T) {
        check(borrowed && value === image)
        borrowed = false
        if (discardOnReturn) discard()
    }

    fun releaseWhenIdle(value: T, engine: OcrEngine?, after: () -> Unit = {}) {
        val done = { try { release(value) } finally { after() } }
        engine?.whenIdle(done) ?: done()
    }

    @Synchronized fun discard() {
        discardOnReturn = borrowed
        if (borrowed) return
        val previous = image ?: return
        image = null
        recycle(previous)
    }
}

internal fun bitmapPool() = ImagePool(
    { w, h -> createBitmap(w, h) }, Bitmap::recycle
)

// Worker-local storage. The caller must only read the requested prefix.
internal class PixelScratch {
    private var pixels = IntArray(0)

    fun get(count: Int): IntArray {
        if (pixels.size < count) pixels = IntArray(count)
        return pixels
    }

    fun clear() { pixels = IntArray(0) }
}
