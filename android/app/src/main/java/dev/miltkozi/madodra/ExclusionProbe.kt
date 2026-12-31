package dev.miltkozi.madodra

import kotlin.math.roundToInt

// VERIFIED_EXCLUDED is the existing log token for an empirical two-frame
// result. Android does not expose occlusion by other compositor surfaces.
internal enum class ExclusionState { PROBING, VERIFIED_EXCLUDED, FALLBACK_HYBRID }

internal fun probeEnvironmentReady(interactive: Boolean, locked: Boolean, permitted: Boolean) =
    interactive && !locked && permitted

internal fun probeViewVisible(attached: Boolean, shown: Boolean, alpha: Float,
                              width: Int, height: Int, visibleWidth: Int, visibleHeight: Int) =
    attached && shown && alpha >= .99f && width > 0 && height > 0 &&
        visibleWidth == width && visibleHeight == height

internal enum class ProbeReason(val code: String) {
    CLEAN("unconfirmed"), OK("ok"), CAPTURED("captured"), DARK_FRAME("dark"), PARTIAL_MARKER("partial"),
    SIZE("size"), BOUNDS("bounds"), MARKER_HIDDEN("marker_hidden"), TIMEOUT("timeout"), ERROR("error")
}

internal data class ProbeResult(val reason: ProbeReason, val lit: Int = 0, val best: Int = 0) {
    val state get() = if (reason == ProbeReason.OK) ExclusionState.VERIFIED_EXCLUDED else ExclusionState.FALLBACK_HYBRID
    val inconclusive get() = reason != ProbeReason.OK && reason != ProbeReason.CAPTURED
    val percent get() = (best * 100 + 32) / 64

    fun report() = when (reason) {
        ProbeReason.OK -> "PASS · 두 프레임에서 마커 미검출 ($percent%) · 실시간 모드에서는 조작 버튼 유입을 계속 검사합니다"
        ProbeReason.CAPTURED -> "FAIL · 캡처에서 마커 검출 ($percent%) · 안전 모드로 동작"
        else -> "FAIL · 제외 여부 확인 불가 · 안전 모드로 동작"
    } + " · ${reason.code}"

    fun summary(w: Int, h: Int, sw: Int, sh: Int) =
        "state=$state reason=${reason.code} percent=$percent w=$w h=$h sw=$sw sh=$sh lit=$lit best=$best"
}

internal val unknownProbe = ProbeResult(ProbeReason.ERROR)
internal val timeoutProbe = ProbeResult(ProbeReason.TIMEOUT)

// The main thread validates the environment and view for each observation.
// A loading frame breaks the clean pair without extending the shared deadline.
internal class ProbeFrames(val deadline: Long) {
    private var firstAt: Long? = null
    private var firstStamp = 0L
    private var lastDark: ProbeResult? = null
    var taken = false
        private set

    // A geometry change invalidates clean samples, but the timeout diagnostic
    // covers the entire probe. Stale callbacks cannot mutate the new generation.
    fun nextGeneration() = ProbeFrames(deadline).also { it.lastDark = lastDark }

    fun timeoutOutcome(): ProbeResult? {
        if (taken) return null
        taken = true
        return lastDark ?: timeoutProbe
    }

    fun accept(result: ProbeResult, now: Long, timestampNs: Long): ProbeResult? {
        if (taken) return null
        if (now >= deadline) return timeoutOutcome()
        val outcome = when {
            result.reason == ProbeReason.DARK_FRAME -> {
                firstAt = null
                lastDark = result
                return null
            }
            result.reason == ProbeReason.CLEAN && result.lit >= 3 && result.best == 0 -> {
                val start = firstAt
                if (start == null) {
                    firstAt = now
                    firstStamp = timestampNs
                    return null
                }
                // Compare intervals within each clock. A delayed callback or a
                // duplicate producer timestamp alone cannot establish separation.
                if (now - start < 64 || timestampNs - firstStamp < 64_000_000L) return null
                result.copy(reason = ProbeReason.OK)
            }
            result.reason == ProbeReason.OK -> unknownProbe
            else -> result
        }
        taken = true
        return outcome
    }
}

// The overlay and projection callback report current-orientation coordinates.
// Fit the complete logical display into the output, including centered letterboxing.
internal fun Box.fit(sw: Int, sh: Int, w: Int, h: Int, taskW: Int = sw, taskH: Int = sh): Box {
    val scale = CaptureTransform(sw, sh, w, h, taskW, taskH).scale
    fun x(v: Int) = ((w - sw * scale) / 2 + v * scale).roundToInt()
    fun y(v: Int) = ((h - sh * scale) / 2 + v * scale).roundToInt()
    return Box(x(x), y(y), x(right) - x(x), y(bottom) - y(y))
}

internal fun markerBox(sw: Int, sh: Int, safe: SafeArea): Box? {
    val width = sw - safe.left - safe.right
    val height = sh - safe.top - safe.bottom
    if (width < 96 || height < 96) return null
    val side = if (minOf(sw, sh) > 720) 48 else 32
    return Box(safe.left + (width - side) / 2, safe.top + (height - side) / 2, side, side)
}

// Clip in the layer's local coordinates, then translate to screen coordinates
// before applying the projection's fit/letterbox transform.
internal fun Box.markerOnScreen(clip: Box, originX: Int, originY: Int, sw: Int, sh: Int): Box? {
    if (x < clip.x || y < clip.y || right > clip.right || bottom > clip.bottom) return null
    return copy(x = x + originX, y = y + originY).takeIf {
        it.x >= 0 && it.y >= 0 && it.right <= sw && it.bottom <= sh
    }
}

internal const val MAGENTA = -65281
internal const val CYAN = -16711681
internal fun markerColor(x: Int, y: Int) = if ((x + y) % 2 == 0) MAGENTA else CYAN

internal fun interface Rgb { fun at(x: Int, y: Int): Int }

/** One fresh post-commit image. Missing evidence of a usable frame is never a pass. */
internal fun inspectMarker(marker: Box, width: Int, height: Int, rgb: Rgb): ProbeResult {
    if (marker.w < 16 || marker.h < 16) return ProbeResult(ProbeReason.SIZE)
    if (marker.x < 2 || marker.y < 2 || marker.right + 2 > width || marker.bottom + 2 > height)
        return ProbeResult(ProbeReason.BOUNDS)

    var best = 0
    for (dy in -2..2) for (dx in -2..2) {
        var pink = 0
        var blue = 0
        for (j in 0..7) for (i in 0..7) {
            // Use cell centers to avoid resampling seams. At 79% opacity the
            // dominant channels are >=201 and the suppressed channel <=54.
            val x = marker.x + ((2 * i + 1) * marker.w / 16) + dx
            val y = marker.y + ((2 * j + 1) * marker.h / 16) + dy
            val c = rgb.at(x, y)
            val r = c ushr 16 and 255
            val g = c ushr 8 and 255
            val b = c and 255
            if (b >= 162) {
                if (markerColor(i, j) == MAGENTA && r >= 162 && r - g >= 88) pink++
                if (markerColor(i, j) == CYAN && g >= 162 && g - r >= 88) blue++
            }
        }
        // Balanced correlation avoids treating a flat cyan sky as a checkerboard.
        best = maxOf(best, 2 * minOf(pink, blue))
    }
    var lit = 0
    // Cell centers of a 16 x 10 grid inside the central 80%, away from letterboxes.
    for (y in 0 until 10) for (x in 0 until 16) {
        val c = rgb.at(width * (5 + 2 * x) / 40, height * (7 + 4 * y) / 50)
        if (maxOf(c ushr 16 and 255, c ushr 8 and 255, c and 255) >= 8) lit++
    }
    val reason = when {
        best >= 36 -> ProbeReason.CAPTURED
        best > 0 -> ProbeReason.PARTIAL_MARKER
        lit < 3 -> ProbeReason.DARK_FRAME
        else -> ProbeReason.CLEAN
    }
    return ProbeResult(reason, lit, best)
}
