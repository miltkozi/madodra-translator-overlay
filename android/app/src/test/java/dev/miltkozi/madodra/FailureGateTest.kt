package dev.miltkozi.madodra

import org.junit.Assert.*
import org.junit.Test

class FailureGateTest {
    private var now = 0L
    private val gate = FailureGate { now }
    private val input = listOf("テスト")
    private fun reject(kind: Failure, batch: List<String>? = input) {
        val e = assertThrows(TranslationError::class.java) {
            gate.run(batch) { throw TranslationError(kind) }
        }
        assertFalse(e.suppressedRequest)
        assertEquals(kind, e.kind)
    }
    private fun blocked(batch: List<String>? = input) {
        assertTrue(assertThrows(TranslationError::class.java) { gate.run(batch) { fail() } }.suppressedRequest)
    }

    @Test fun inputWaitsForDifferentText() {
        reject(Failure.Input)
        now += 100000
        blocked()
        assertEquals(1, gate.run(listOf("別")) { 1 })
    }

    @Test fun authQuotaAndEndpointSuspendUntilExplicitReset() {
        for (kind in listOf(Failure.Auth, Failure.Quota, Failure.Endpoint)) {
            reject(kind)
            now += 100000
            blocked(listOf("別"))
            blocked(null)
            gate.reset()
            assertEquals(1, gate.run(input) { 1 })
        }
    }

    @Test fun protocolAllowsOneDelayedRetryPerBatch() {
        reject(Failure.Protocol)
        now = 1999
        blocked()
        now++
        reject(Failure.Protocol)
        now = 50000
        blocked()
        assertEquals(1, gate.run(listOf("別")) { 1 })
    }

    @Test fun probesHaveTimedRetriesWithoutAnInput() {
        repeat(3) {
            reject(Failure.Protocol, null)
            blocked(null)
            now += 2000
        }
    }

    @Test fun transientAndRateLimitBackoffCapsAndResets() {
        for ((index, wait) in listOf(2, 4, 8, 16, 30, 30).withIndex()) {
            reject(if (index % 2 == 0) Failure.Network else Failure.RateLimit)
            now += wait * 1000 - 1
            blocked(listOf("別"))
            now++
        }
        gate.run(input) { Unit }
        reject(Failure.RateLimit)
        now += 2000
        gate.run(input) { Unit }
    }

    @Test fun replyBudgetsUseEncodedBytes() {
        val replies = Replies()
        val size = "🌟".repeat(4096)
        repeat(32) { replies.add(size) }
        assertEquals(512 * 1024, replies.array().sumOf { it.size })
        assertThrows(TranslationError::class.java) { replies.add("a") }
        assertThrows(TranslationError::class.java) { Replies().add(size + "a") }
    }
}
