package dev.miltkozi.madodra

import android.view.WindowManager.LayoutParams
import java.io.Closeable

/** A hidden child alone leaves a touchable, obscuring overlay window. */
internal class PillBlanking(private val params: LayoutParams, private val update: () -> Unit) : Closeable {
    private var savedFlags: Int? = null
    private var savedAlpha = 1f

    fun blank() {
        if (savedFlags != null) return
        savedFlags = params.flags
        savedAlpha = params.alpha
        params.flags = params.flags or LayoutParams.FLAG_NOT_TOUCHABLE
        params.alpha = 0f
        update()
    }

    fun restore() {
        params.flags = savedFlags ?: return
        params.alpha = savedAlpha
        update()
        savedFlags = null
    }

    override fun close() = restore()
}
