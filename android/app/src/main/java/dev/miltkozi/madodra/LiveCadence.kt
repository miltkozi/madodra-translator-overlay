package dev.miltkozi.madodra

import java.util.zip.CRC32

// Projection queue only. Keep a single callback so an earlier native deadline
// can replace an outstanding thermal poll without creating a second poll loop.
internal class PendingPoll(
    private val post: (Runnable, Long) -> Unit,
    private val remove: (Runnable) -> Unit
) {
    private var action: Runnable? = null
    private var scheduledAt = 0L

    fun cancel() {
        action?.let(remove)
        action = null
    }

    fun schedule(now: Long, delay: Long, poll: () -> Unit) {
        cancel()
        scheduledAt = now + delay
        val task = Runnable {
            action = null
            poll()
        }
        action = task
        post(task, delay)
    }

    fun advance(now: Long, dueAt: Long) {
        val task = action ?: return
        if (dueAt < 0 || dueAt >= scheduledAt) return
        remove(task)
        scheduledAt = maxOf(now, dueAt)
        post(task, scheduledAt - now)
    }
}

// The core owns motion classification and the 400 ms full UI OCR gate.
// Check a moving scene twice per settle interval, then slow down on stable UI.
internal class LiveCadence(private val mode: Mode, private val advance: (Long) -> Unit = {}) {
    var ui = mode == Mode.AUTO
        private set
    private var nativeDueAt = -1L
    private var retryAt = -1L
    private var settling = false
    private var quietSince = -1L
    private var dark = false

    private var remaining = 0
    private var reading = 0L
    private var startedAt = 0L
    private var lastFingerprint = -1L
    private var emptyCount = 0
    private var nextRead = 0L
    private var sameEmpty: Boolean? = null

    // Only failed jobs need a local cooldown. Continue feeding changes into
    // native observation while dispatch is disabled.
    fun deferOcr(now: Long) {
        retryAt = now + 1000
        advance(retryAt)
    }

    fun retryDue(now: Long) = retryAt >= 0 && now >= retryAt
    fun allowOcr(now: Long) = now >= retryAt

    // A poll advanced by result() may already have run with a busy slot.
    // Recheck the latest deadline on the projection queue after release.
    fun slotReleased() {
        if (nativeDueAt >= 0) advance(maxOf(nativeDueAt, retryAt))
    }

    // After one empty verification the core waits for a clear. A transient
    // animation can clear the snapshot and settle back on the same empty
    // screen. Keep a short-lived fingerprint, never a copy of its pixels.
    private fun fingerprint(frame: Plane) = CRC32().apply { update(frame.bytes.duplicate()) }.value

    private fun resetEmpty() {
        reading = 0
        emptyCount = 0
        nextRead = 0
        sameEmpty = null
    }

    fun started(decision: Decision, frame: Plane, now: Long) {
        if (!ui || !decision.ui || decision.crop != null) return
        val key = fingerprint(frame)
        if (key != lastFingerprint || now - startedAt > 3000) resetEmpty()
        lastFingerprint = key
        reading = decision.ticket
        startedAt = now
    }

    fun result(ticket: Long, captions: Int, dueAt: Long = -1) {
        if (ticket == 0L || ticket != reading) return
        reading = 0
        nativeDueAt = dueAt
        if (dueAt >= 0) advance(dueAt)
        settling = false
        if (captions != 0) {
            resetEmpty()
            return
        }
        emptyCount = minOf(4, emptyCount + 1)
        // Local repeat suppression only applies to a re-trigger after motion.
        // Verification of a published batch always uses its native deadline.
        if (emptyCount >= 2) nextRead = startedAt + 1200L + (emptyCount - 2) * 300L
        // Motion may have arrived while the worker was recognizing this frame.
        sameEmpty = null
    }

    // Popup tiles need two displayed observations. A final producer update
    // may arrive during OCR, before the new snapshot can watch those tiles.
    fun published() {
        if (ui) {
            remaining = 2
            quietSince = -1L
        }
    }

    fun shouldIngest(fresh: Boolean, current: Long, retry: Boolean, frame: Plane? = null,
                     now: Long = 0L): Boolean {
        if (retry) {
            retryAt = -1
            quietSince = -1L
            resetEmpty()
        }
        if (fresh && ui) {
            // An animated producer can submit the exact same menu repeatedly.
            // Changed frames always reach the native popup detector and arm
            // both retained checks, including during an empty-screen delay.
            remaining = maxOf(remaining, 2)
            if (frame?.rgbChanged != false) {
                quietSince = -1L
                sameEmpty = null
                return true
            }
        }
        // A published ticket remains selected even after the two popup polls.
        // Never let their exhaustion or a previous empty streak lose verification.
        if (ui && current != 0L && nativeDueAt >= 0 && now >= nativeDueAt) return true
        // Never slow capture, verification, a changed frame or a published
        // popup watch. Only defer a settled, unoccupied re-trigger. At expiry
        // current == 0 guarantees another poll even if the producer stopped.
        if (ui && current == 0L && emptyCount >= 2 && now >= nativeDueAt && now < nextRead && frame != null) {
            if (sameEmpty == null) sameEmpty = fingerprint(frame) == lastFingerprint
            if (sameEmpty == true) return false
            resetEmpty()
        }
        if (fresh || current == 0L || !ui || retry) return true
        if (remaining == 0) return false
        remaining--
        return true
    }

    fun observe(decision: Decision, now: Long, darkFrame: Boolean = false) {
        val wasUi = ui
        ui = mode == Mode.AUTO && decision.ui
        if (!ui || decision.crop != null) resetEmpty()
        else if (decision.clear) {
            reading = 0
            sameEmpty = null
        }
        val wasDark = dark
        dark = darkFrame && decision.crop == null && decision.ticket == 0L && mode != Mode.SCAN_PENDING
        // A sampled blackout only affects scheduling. Never skip verification,
        // native debounce, or a ticket on the strength of sampled pixels.
        if (decision.ticket != 0L || decision.crop != null || (!ui && !dark) || (decision.clear && !dark)) {
            quietSince = -1L
        } else if (quietSince < 0 || wasUi != ui || wasDark != dark) quietSince = now
        nativeDueAt = if (decision.nextDueMs < 0) -1 else now + decision.nextDueMs
        if (!ui) remaining = 0
        if (!ui || nativeDueAt < 0 || decision.ticket != 0L) settling = false
        else if (decision.clear) settling = true
    }

    fun delay(thermal: Int, now: Long): Long {
        val minimum = pollingMs(thermal)
        val steps = if (quietSince < 0) 0L else ((now - quietSince) / 1000L).coerceIn(0L, 2L)
        val base = if (ui) maxOf(minimum, if (thermal == 1) 325L else 300L) else minimum
        val normal = if (settling && now < nativeDueAt && !(dark && steps > 0)) maxOf(minimum, 200L)
            else minOf(1000L, base + steps * if (ui) 50L else 40L)
        val due = maxOf(nativeDueAt, retryAt)
        return if (due > now) minOf(normal, due - now) else normal
    }
}
