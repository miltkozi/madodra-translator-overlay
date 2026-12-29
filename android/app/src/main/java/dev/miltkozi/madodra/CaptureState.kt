package dev.miltkozi.madodra

enum class Mode { STORY, SCAN_PENDING, SCAN_FROZEN, HIDDEN }

internal class CaptureState {
    var mode = Mode.STORY
        private set
    var visible = true
        private set
    val active get() = if (visible) mode else Mode.HIDDEN

    fun choose(next: Mode) {
        require(next != Mode.SCAN_FROZEN)
        mode = if (next == Mode.SCAN_PENDING && !visible) Mode.STORY else next
    }

    fun published() {
        if (active == Mode.SCAN_PENDING) mode = Mode.SCAN_FROZEN
    }

    fun displayChanged(isVisible: Boolean = visible) {
        visible = isVisible
        // Even a pending tap belongs to the old screen. Never transfer it to the new one.
        if (mode == Mode.SCAN_PENDING || mode == Mode.SCAN_FROZEN) mode = Mode.STORY
    }
}

/**
 * Android's user-choice result cannot prove exclusion on each live frame.
 * Only a manual scan can paint in place and only after both windows commit
 * transparent content. No reader stays connected while that result is visible.
 */
internal class OverlayExclusion(
    private val mode: Mode, private val requested: Boolean, previousScanVisible: Boolean = false
) {
    val needsBlank = mode == Mode.SCAN_PENDING || (previousScanVisible && mode == Mode.STORY)
    private var layer = false
    private var pill = false
    private var consumed = false
    fun committed(captionWindow: Boolean): Boolean {
        if (consumed) return false
        if (captionWindow) layer = true else pill = true
        return layer && pill
    }
    fun takeFrame(): Boolean {
        if (!needsBlank || !layer || !pill || consumed) return false
        consumed = true
        return true
    }
    val inPlace get() = requested && mode == Mode.SCAN_PENDING && consumed
}

internal fun releaseAll(vararg actions: () -> Unit) {
    for (action in actions) {
        try { action() } catch (_: Exception) {
            // A revoked window or a stopped projection must not strand other resources.
        }
    }
}

/** Includes rollback if either add, initial layout or listener registration fails. */
internal class OverlayWindows(private val removeLayer: () -> Unit, private val removePill: () -> Unit) {
    private var layer = false
    private var pill = false
    fun attach(addLayer: () -> Unit, addPill: () -> Unit, setup: () -> Unit) {
        try {
            addLayer()
            layer = true
            addPill()
            pill = true
            setup()
        } catch (e: Exception) {
            close()
            throw e
        }
    }

    fun close() = releaseAll(
        { if (pill) { removePill(); pill = false } },
        { if (layer) { removeLayer(); layer = false } }
    )
}
