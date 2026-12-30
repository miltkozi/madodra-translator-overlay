package dev.miltkozi.madodra

internal const val GRIP_DP = 22
internal const val GRIP_TOUCH_DP = 32

internal inline fun screenBounds(width: Int, height: Int, locate: (IntArray) -> Unit): Box {
    val origin = IntArray(2)
    locate(origin)
    return Box(origin[0], origin[1], width, height)
}

internal data class PillFrame(
    val pill: Box, val grip: Box, val previousGrip: Box? = null,
    val mask: Box = pill, val multipleMoves: Boolean = false, val recapture: Boolean = false
)

// Pre-draw can run ahead of the compositor. A late poll can still receive
// a frame queued during the drag, so compare production time with the deadline.
internal class PillPositions {
    @Volatile var current: PillFrame? = null
        private set
    private var settleUntil = 0L
    private var pendingRecovery = false

    @Synchronized fun publish(pill: Box, grip: Box, now: Long) {
        val old = current
        if (old == null) current = PillFrame(pill, grip)
        else if (old.pill != pill || old.grip != grip) {
            settleUntil = now + 250L
            current = PillFrame(pill, grip, old.grip, old.mask.union(pill), old.previousGrip != null)
        }
    }

    @Synchronized fun clear() {
        current = null
        pendingRecovery = false
    }

    @Synchronized fun forFrame(now: Long, capturedAt: Long = 0L, live: Boolean = false): PillFrame? {
        val seen = current ?: return null
        // Only live capture skips ambiguous frames. A later verified frame
        // or an immediate recapture supersedes the pending reader refresh.
        pendingRecovery = live && seen.multipleMoves && now < settleUntil
        if (seen.previousGrip == null || now < settleUntil) return seen
        val settled = PillFrame(seen.pill, seen.grip)
        current = settled
        if (capturedAt > 0 && capturedAt in settleUntil..now) return settled
        // A single move can still be verified at both positions. A stale or
        // unclocked frame after a longer drag needs a clean surface snapshot.
        return if (seen.multipleMoves) seen.copy(recapture = true) else seen
    }

    // Consult on every live poll, even when the producer has stopped drawing.
    // A further move extends the deadline. Retire the sweep atomically, then
    // rebind outside the lock so WindowManager never waits on a reader change.
    @Synchronized private fun recoveryDelay(now: Long): Long? {
        if (!pendingRecovery) return null
        if (now < settleUntil) return settleUntil - now
        pendingRecovery = false
        current = current?.let { PillFrame(it.pill, it.grip) }
        return 0L
    }

    fun nextPoll(now: Long, normal: Long, refresh: () -> Unit): Long {
        val delay = recoveryDelay(now) ?: return normal
        if (delay > 0) return minOf(normal, delay)
        refresh()
        return minOf(normal, 100L)
    }
}

/** State transitions use uptime, the same clock as View.postAtTime. */
internal class PillState {
    var until = 0L
        private set
    val expanded get() = until != 0L
    val alpha get() = if (expanded) .88f else .52f

    fun open(now: Long) { until = now + 4000 }
    fun collapse() { until = 0 }
    fun expire(now: Long) {
        if (now >= until) collapse()
    }

    // Draw and sample the same visual bounds, excluding transparent touch padding.
    fun gripBox(touch: Box, diameter: Int) = if (expanded) touch else
        Box(touch.x + (touch.w - diameter) / 2, touch.y + (touch.h - diameter) / 2, diameter, diameter)
}

// With window opacity above 50%, the high channels still exceed the low
// channel even against an opposite-colored background. Keep all three
// signatures distinct so uniform scenery cannot trigger the veto.
internal val gripColors = intArrayOf(MAGENTA, CYAN, -256)
internal fun matchesGripColor(i: Int, rgb: Int) =
    (0..2).all { channel ->
        val mask = 128 shl (channel * 8)
        (rgb and mask) == (gripColors[i] and mask)
    }

internal fun matchesGrip(area: Box, pixels: Rgb): Boolean {
    val x = area.x + area.w / 2
    val step = maxOf(1, area.h / 26)
    val ring = maxOf(2, area.h / 6)
    if (ring >= area.w / 2) return false
    for (i in gripColors.indices) {
        val y = area.y + area.h * (i + 1) / 4
        if (!matchesGripColor(i, pixels.at(x, y))) return false
        // A dot has area on both axes. Three isolated game pixels cannot veto.
        if (!matchesGripColor(i, pixels.at(x - step, y)) && !matchesGripColor(i, pixels.at(x + step, y))) return false
        if (!matchesGripColor(i, pixels.at(x, y - step)) && !matchesGripColor(i, pixels.at(x, y + step))) return false
        // The #272538 plate at 52% opacity stays below 153 even over white.
        for (side in -1..1 step 2) {
            val plate = pixels.at(x + side * ring, y)
            if ((0..2).any { (plate ushr (it * 8) and 255) > 160 }) return false
        }
    }
    return true
}
