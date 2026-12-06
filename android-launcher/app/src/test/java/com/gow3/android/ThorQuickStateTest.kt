package com.gow3.android

import com.gow3.android.data.*
import java.io.File
import java.io.IOException
import java.nio.file.Files
import org.junit.Assert.*
import org.junit.Test

class ThorQuickStateTest {
    private val identity = ThorQuickStateStore.Identity("CUSA01623", "1".repeat(64), "2".repeat(64), "3".repeat(64), "4".repeat(64))
    private fun withStore(test: (ThorQuickStateStore, File) -> Unit) {
        val root = Files.createTempDirectory("thor-state-test").toFile()
        try { test(ThorQuickStateStore(File(root, "states")), root) } finally { root.deleteRecursively() }
    }
    private fun publish(store: ThorQuickStateStore, label: String = "Test") =
        store.publish(ThorQuickStateStore.Slot.QUICK, identity, label, "test", "a".repeat(40), 100, 1000) {
            it.write("synthetic-state-fixture".toByteArray())
        }

    @Test fun roundTripPreservesBothGenerationsAndGameSaves() = withStore { store, root ->
        val savedata = File(root, "gow3port/user/savedata/unchanged").apply { parentFile!!.mkdirs(); writeText("save") }
        val first = publish(store, "First"); val second = publish(store, "Second")
        assertNotEquals(first.id, second.id)
        assertEquals(2, store.scan().records.size)
        assertEquals("synthetic-state-fixture", store.verify(first, identity).readText())
        assertEquals("synthetic-state-fixture", store.verify(second, identity).readText())
        assertEquals("save", savedata.readText())
    }

    @Test fun interruptedCaptureCannotReplacePreviousGeneration() = withStore { store, _ ->
        val first = publish(store)
        assertThrows(IOException::class.java) {
            store.publish(ThorQuickStateStore.Slot.QUICK, identity, "broken", "test", "a".repeat(40), 0, 100) {
                it.write(byteArrayOf(1, 2, 3)); throw IOException("interrupted")
            }
        }
        assertEquals(listOf(first), store.scan().records)
        store.verify(first, identity)
    }

    @Test fun storageLimitAndEmptyCaptureAreRejected() = withStore { store, _ ->
        assertThrows(IOException::class.java) {
            store.publish(ThorQuickStateStore.Slot.QUICK, identity, "budget", "test", "a".repeat(40), 0, 2) {
                it.write(byteArrayOf(1, 2, 3))
            }
        }
        assertThrows(IllegalArgumentException::class.java) {
            store.publish(ThorQuickStateStore.Slot.QUICK, identity, "empty", "test", "a".repeat(40), 0, 2) { }
        }
        assertTrue(store.scan().records.isEmpty())
    }

    @Test fun incompatibleDriverAndModifiedPayloadCannotRestore() = withStore { store, _ ->
        val record = publish(store)
        assertThrows(IllegalArgumentException::class.java) { store.verify(record, identity.copy(driver = "5".repeat(64))) }
        val payload = store.verify(record, identity)
        payload.writeBytes(ByteArray(record.bytes.toInt())) // Same size, different hash.
        assertThrows(IllegalArgumentException::class.java) { store.verify(record, identity) }
    }

    @Test fun duplicateMetadataAndTraversalAreRejected() = withStore { store, _ ->
        val record = publish(store)
        val metadata = File(store.verify(record, identity).parentFile, "manifest.properties")
        metadata.appendText("\nschema=1\n")
        assertEquals(1, store.scan().rejected)
        assertTrue(store.scan().records.isEmpty())
        assertThrows(IllegalArgumentException::class.java) { store.verify(record.copy(id = "../escape"), identity) }
    }

    @Test fun unsupportedBackendCreatesNothing() = withStore { store, root ->
        val service = ThorQuickStateService(store, ThorUnavailableStateBackend)
        assertThrows(IllegalStateException::class.java) {
            service.save(ThorQuickStateStore.Slot.QUICK, "x", "test", "a".repeat(40), 0, 100)
        }
        assertFalse(File(root, "states").exists())
    }

    @Test fun symlinkedStateIsRejectedWithoutReadingItsTarget() = withStore { store, root ->
        val record = publish(store)
        val payload = store.verify(record, identity)
        val external = File(root, "other").apply { writeText("private") }
        payload.delete(); Files.createSymbolicLink(payload.toPath(), external.toPath())
        assertEquals(1, store.scan().rejected)
        assertEquals("private", external.readText())
    }

    @Test fun symlinkedGenerationIsRejected() = withStore { store, root ->
        val record = publish(store)
        val generation = store.verify(record, identity).parentFile!!
        val outside = File(root, "outside")
        assertTrue(generation.renameTo(outside))
        Files.createSymbolicLink(generation.toPath(), outside.toPath())
        assertEquals(1, store.scan().rejected)
        assertTrue(File(outside, "state.bin").isFile)
    }
}
