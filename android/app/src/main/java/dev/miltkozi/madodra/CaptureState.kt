package dev.miltkozi.madodra

enum class Mode { STORY, AUTO, SCAN_PENDING, SCAN_FROZEN, UI_IDLE, HIDDEN }

internal enum class ActiveChip { STORY, AUTO, UI, HIDE }
internal val Mode.chip get() = when (this) {
    Mode.STORY -> ActiveChip.STORY
    Mode.AUTO -> ActiveChip.AUTO
    Mode.HIDDEN -> ActiveChip.HIDE
    else -> ActiveChip.UI
}

internal const val SCAN_LABEL = "UI 스캔"
internal fun scanTap() = Mode.SCAN_PENDING

internal const val PROBE_POLL_MS = 150L
internal const val PROBE_TIMEOUT_MS = 6000L
internal enum class ProbeStep { WAIT, READY, TIMEOUT }

// Window rotation and task resizing may arrive in either order. A generation
// needs two aligned readings, but all generations of the same probe share a deadline.
internal class ProbeSettlement(val samples: ProbeFrames) {
    val deadline get() = samples.deadline
    private var alignedSince: Long? = null

    fun sample(now: Long, sw: Int, sh: Int, w: Int, h: Int): ProbeStep {
        if (now >= deadline) return ProbeStep.TIMEOUT
        if (minOf(sw, sh, w, h) <= 0 || (sw > sh) != (w > h)) {
            alignedSince = null
            return ProbeStep.WAIT
        }
        val since = alignedSince ?: now.also { alignedSince = it }
        return if (now - since >= PROBE_POLL_MS) ProbeStep.READY else ProbeStep.WAIT
    }
}

internal class CaptureState {
    var mode = Mode.STORY
        private set
    var visible = true
        private set
    var width = 0
        private set
    var height = 0
        private set
    private var screenWidth = 0
    private var screenHeight = 0
    private var screenRotation = 0
    private var dpi = 0
    private var reserved = SafeArea()
    private var visibleInsets = SafeArea()
    var proofEpoch = 0L
        private set
    private var hasContentCallbacks = false
    private var enabled = false
    private var preferredLiveMode = Mode.AUTO
    private var probeFrames: ProbeFrames? = null
    private var revokedLayerPending = false
    var exclusion = ExclusionState.FALLBACK_HYBRID
        private set
    val live get() = visible && exclusion == ExclusionState.VERIFIED_EXCLUDED
    val active get() = when {
        !visible -> Mode.HIDDEN
        mode == Mode.AUTO && !live -> Mode.STORY
        else -> mode
    }

    fun beginSession(api: Int, requested: Boolean, w: Int = 0, h: Int = 0, rotation: Int = 0,
                     density: Int = 0, safe: SafeArea = SafeArea(), shown: SafeArea = SafeArea()) {
        dpi = density
        reserved = safe
        visibleInsets = shown
        screenRotation = rotation
        screenWidth = w
        screenHeight = h
        width = w
        height = h
        hasContentCallbacks = api >= 34
        enabled = hasContentCallbacks && requested
        preferredLiveMode = Mode.AUTO
        probeFrames = null
        recheck()
    }

    // A pill choice changes the pipeline, never the empirical probe epoch.
    private fun recheck() {
        proofEpoch++
        if (exclusion != ExclusionState.PROBING || !visible) probeFrames = null
        exclusion = if (enabled && visible) ExclusionState.PROBING else ExclusionState.FALLBACK_HYBRID
    }

    fun beginProbe(now: Long): ProbeSettlement {
        check(exclusion == ExclusionState.PROBING)
        proofEpoch++
        val samples = probeFrames?.nextGeneration() ?: ProbeFrames(now + PROBE_TIMEOUT_MS)
        probeFrames = samples
        return ProbeSettlement(samples)
    }

    fun finishProbe(result: ProbeResult) {
        if (!enabled || !visible || exclusion != ExclusionState.PROBING) return
        probeFrames = null
        exclusion = if (result.state == ExclusionState.VERIFIED_EXCLUDED && !result.inconclusive)
            ExclusionState.VERIFIED_EXCLUDED else ExclusionState.FALLBACK_HYBRID
        if (mode == Mode.STORY || mode == Mode.AUTO) mode = if (live) preferredLiveMode else Mode.STORY
    }

    fun revoke(epoch: Long): Boolean {
        if (epoch != proofEpoch || !live) return false
        revokedLayerPending = true
        exclusion = ExclusionState.FALLBACK_HYBRID
        if (mode == Mode.AUTO) mode = Mode.STORY
        return true
    }

    // Keep the barrier armed across intervening mode taps and stale callbacks.
    fun captureBarrier(previousScanVisible: Boolean) =
        OverlayExclusion(active, requested = true, previousLayerVisible = previousScanVisible || revokedLayerPending)

    fun blankCommitted() { revokedLayerPending = false }

    fun choose(next: Mode) {
        require(next != Mode.SCAN_FROZEN)
        if (live && (next == Mode.AUTO || next == Mode.STORY)) preferredLiveMode = next
        mode = when {
            next == Mode.SCAN_PENDING && !visible -> Mode.STORY
            next == Mode.AUTO && !live -> Mode.STORY
            else -> next
        }
    }

    fun published(hasCaptions: Boolean = true) {
        if (active == Mode.SCAN_PENDING) mode = if (hasCaptions) Mode.SCAN_FROZEN else Mode.UI_IDLE
    }

    fun clearFrozen(): Boolean {
        if (mode != Mode.SCAN_FROZEN) return false
        mode = Mode.UI_IDLE
        return true
    }

    // One UI can echo both callbacks on every surface attachment. Only an
    // actual change may invalidate the probe, frozen scan or translation ticket.
    fun resize(w: Int, h: Int): Boolean {
        if (w <= 0 || h <= 0 || (w == width && h == height)) return false
        width = w
        height = h
        return displayChanged()
    }

    fun visibilityChanged(value: Boolean): Boolean {
        if (value == visible) return false
        visible = value
        return displayChanged()
    }

    fun configurationChanged(w: Int, h: Int, rotation: Int = screenRotation, density: Int = dpi,
                             safe: SafeArea = reserved, shown: SafeArea = visibleInsets): Boolean {
        if (w <= 0 || h <= 0 || (w == screenWidth && h == screenHeight && rotation == screenRotation &&
                dpi == density && reserved == safe && visibleInsets == shown)) return false
        dpi = density
        reserved = safe
        visibleInsets = shown
        screenRotation = rotation
        screenWidth = w
        screenHeight = h
        // API 34+ reports the selected task's dimensions separately.
        if (!hasContentCallbacks) {
            width = w
            height = h
        }
        return displayChanged()
    }

    private fun displayChanged(): Boolean {
        recheck()
        // Even a pending tap belongs to the old screen. Never transfer it to the new one.
        if (mode == Mode.SCAN_PENDING || mode == Mode.SCAN_FROZEN) mode = Mode.STORY
        return true
    }
}

/**
 * A one-shot scan always requires two committed blank windows, even in live mode.
 * Its frozen-state reader only compares unmasked pixels to dismiss stale results.
 */
internal class OverlayExclusion(
    private val mode: Mode, private val requested: Boolean, previousLayerVisible: Boolean = false
) {
    val needsBlank = mode == Mode.SCAN_PENDING || (previousLayerVisible && (mode == Mode.STORY || mode == Mode.AUTO))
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
        try { action() } catch (_: LinkageError) {
            // Continue cleanup even when native teardown is unavailable.
        } catch (_: Exception) {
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
