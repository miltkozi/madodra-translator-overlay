package dev.miltkozi.madodra

import org.junit.Assert.*
import org.junit.Test

class CredentialSlotsTest {
    private val base = "openai_compat|https://example.com"

    // Like Android, even a failed write changes the live map.
    private class Disk(initial: Map<String, String>) {
        private val live = initial.toMutableMap()
        private var durable = live.toMap()
        var failAt = 0
        var writes = 0
        val file = PreferenceFile({ live.toMap() }) { patch ->
            for ((name, value) in patch) {
                if (value == null) live.remove(name) else live[name] = value as String
            }
            val ok = ++writes != failAt
            if (ok) durable = live.toMap()
            ok
        }
        fun reopen() = Disk(durable)
    }

    @Test fun failureBeforePointerCommitPreservesLegacyAndVersionedKeys() {
        for (prior in 0..2) for (failSettings in listOf(false, true)) {
            val data = Disk(mapOf(base to "cipher0"))
            val settings = Disk(mapOf("model" to "0"))
            val slots = CredentialSlots(data.file, settings.file)
            for (i in 1..prior) slots.replace(base, "cipher$i", mapOf("model" to "$i"))
            val failing = if (failSettings) settings else data
            failing.failAt = failing.writes + 1
            assertThrows(IllegalStateException::class.java) {
                slots.replace(base, "new", mapOf("model" to "new", "provider" to "other"))
            }
            assertEquals("cipher$prior", slots.read(base))
            assertEquals("$prior", settings.file.values()["model"])
            assertNull(settings.file.values()["provider"])
            settings.file.commit(mapOf("terms" to "later"))
            val reopened = settings.reopen()
            assertEquals("$prior", reopened.file.values()["model"])
            assertEquals("cipher$prior", CredentialSlots(data.reopen().file, reopened.file).read(base))
        }
    }

    @Test fun interruptedAfterStagingLeavesOldPointerAndCleanupFailureKeepsNewSelection() {
        val data = Disk(mapOf(base to "legacy"))
        val settings = Disk(mapOf("model" to "old"))
        val interrupted = PreferenceFile(settings.file.values) { throw SimulatedExit() }
        assertThrows(SimulatedExit::class.java) {
            CredentialSlots(data.file, interrupted).replace(base, "staged", mapOf("model" to "new"))
        }
        assertEquals("legacy", CredentialSlots(data.reopen().file, settings.file).read(base))
        data.failAt = data.writes + 2
        val slots = CredentialSlots(data.file, settings.file)
        slots.replace(base, "saved", mapOf("model" to "new"))
        assertEquals("new", settings.reopen().file.values()["model"])
        assertEquals("saved", CredentialSlots(data.reopen().file, settings.reopen().file).read(base))
        slots.remove(base)
        assertNull(slots.read(base))
        assertTrue(data.file.values().isEmpty())
    }

    private class SimulatedExit : Error()

    @Test fun savedModelMustFitTheJniUtf8Limit() {
        val config = Configuration(Provider.OPENAI, model = "가".repeat(1365) + "x")
        config.validateModel()
        for (model in listOf(config.model + "x", "a".repeat(4097), "  ", "a\u0000b")) {
            assertThrows(IllegalArgumentException::class.java) { config.copy(model = model).validateModel() }
        }
    }

    @Test fun terminationAfterPointerCommitRequiresNoCleanupToRecoverTheNewPair() {
        val data = Disk(mapOf(base to "legacy"))
        val settings = Disk(mapOf("model" to "old"))
        val interrupted = PreferenceFile(settings.file.values) { patch ->
            settings.file.commit(patch.mapValues { it.value as String? })
            throw SimulatedExit()
        }
        assertThrows(SimulatedExit::class.java) {
            CredentialSlots(data.file, interrupted).replace(base, "staged", mapOf("model" to "new"))
        }
        val reopened = settings.reopen()
        assertEquals("new", reopened.file.values()["model"])
        assertEquals("legacy", data.reopen().file.values()[base])
        assertEquals("staged", CredentialSlots(data.reopen().file, reopened.file).read(base))
    }

    @Test fun failedDeselectLeavesEveryCiphertextIntact() {
        for (prior in 0..2) {
            val data = Disk(mapOf(base to "legacy"))
            val settings = Disk(emptyMap())
            val slots = CredentialSlots(data.file, settings.file)
            repeat(prior) { slots.replace(base, "current", emptyMap()) }
            val before = data.writes
            settings.failAt = settings.writes + 1
            assertThrows(IllegalStateException::class.java) { slots.remove(base) }
            assertEquals(before, data.writes)
            val original = if (prior == 0) "legacy" else "current"
            assertEquals(original, slots.read(base))
            assertEquals(original, CredentialSlots(data.reopen().file, settings.reopen().file).read(base))
        }
    }

    @Test fun interruptedDeletionCannotReviveALegacyCiphertext() {
        val data = Disk(mapOf(base to "legacy", "1|$base" to "current"))
        val settings = Disk(mapOf("active|$base" to "1"))
        val interrupted = PreferenceFile(data.file.values) { throw SimulatedExit() }
        assertThrows(SimulatedExit::class.java) { CredentialSlots(interrupted, settings.file).remove(base) }
        val reopened = settings.reopen()
        assertNull(reopened.file.values()["active|$base"])
        val slots = CredentialSlots(data.reopen().file, reopened.file)
        assertNull(slots.read(base))
        slots.replace(base, "replacement", emptyMap())
        assertEquals("replacement", slots.read(base))
    }

    @Test fun laterReplacementRetriesFailedMigrationCleanup() {
        val data = Disk(mapOf(base to "legacy", "elsewhere" to "other"))
        val settings = Disk(emptyMap())
        data.failAt = 2
        CredentialSlots(data.file, settings.file).replace(base, "first", emptyMap())
        val reopened = data.reopen()
        assertEquals("legacy", reopened.file.values()[base])
        val slots = CredentialSlots(reopened.file, settings.reopen().file)
        slots.replace(base, "second", emptyMap())
        assertEquals("second", slots.read(base))
        assertEquals(mapOf("elsewhere" to "other", "2|$base" to "second"), reopened.reopen().file.values())
    }

    @Test fun failedCiphertextDeletionKeepsRetryVisibleWithoutReusingTheKey() {
        for (version in 0..2) {
            val data = Disk(mapOf(base to "legacy", "elsewhere" to "untouched"))
            val settings = Disk(emptyMap())
            val slots = CredentialSlots(data.file, settings.file)
            repeat(version) { slots.replace(base, "current", emptyMap()) }
            data.failAt = data.writes + 1
            assertThrows(IllegalStateException::class.java) { slots.remove(base) }
            assertNull(slots.read(base))
            val reopened = CredentialSlots(data.reopen().file, settings.reopen().file)
            val status = reopened.status(base) { error("orphan was decrypted") }
            assertEquals(StoredKey.ORPHANED, status)
            assertNull(reopened.read(base))
            for (required in listOf(true, false)) {
                val server = ServerState(true, required, status)
                assertTrue(server.hasKey)
                assertFalse(server.collapsed(false))
                assertEquals(!required, server.ready)
            }
            reopened.remove(base)
            assertEquals(StoredKey.MISSING, reopened.status(base) { it })
            assertNull(reopened.read(base))
            slots.cleanupInactive(base)
            assertEquals(mapOf("elsewhere" to "untouched"), data.reopen().file.values())
        }
    }

    @Test fun settingsSaveRetriesCleanupWithoutDroppingTheActiveCredential() {
        val data = Disk(mapOf(base to "legacy", "1|$base" to "inactive", "2|$base" to "current"))
        val settings = Disk(mapOf("active|$base" to "2"))
        val slots = CredentialSlots(data.file, settings.file)
        slots.cleanupInactive(base)
        assertEquals(mapOf("2|$base" to "current"), data.reopen().file.values())
        assertEquals(StoredKey.VALID, slots.status(base) { it })
        assertEquals("current", slots.read(base))
    }
}
