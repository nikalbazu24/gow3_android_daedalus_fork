package com.gow3.android

import com.gow3.android.data.*
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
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

    private fun payloadFile(root: File, record: ThorQuickStateStore.Record) =
        File(root, "states/${record.identity.title}/${record.slot.id}/${record.id}/state.bin")

    private fun readVerified(store: ThorQuickStateStore, record: ThorQuickStateStore.Record) =
        store.openVerified(record, identity).bufferedReader().use { it.readText() }

    @Test fun roundTripPreservesBothGenerationsAndGameSaves() = withStore { store, root ->
        val savedata = File(root, "gow3port/user/savedata/unchanged").apply { parentFile!!.mkdirs(); writeText("save") }
        val first = publish(store, "First"); val second = publish(store, "Second")
        assertNotEquals(first.id, second.id)
        assertEquals(2, store.scan().records.size)
        assertEquals("synthetic-state-fixture", readVerified(store, first))
        assertEquals("synthetic-state-fixture", readVerified(store, second))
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
        store.openVerified(first, identity).close()
    }

    @Test fun directorySyncFailureBeforePublishRetainsPreviousState() = withStore { store, root ->
        val first = publish(store)
        val locations = mutableListOf<String>()
        val failing = ThorQuickStateStore(File(root, "states")) { path ->
            locations += path.fileName.toString()
            if (path.fileName.toString().startsWith(".pending-")) {
                throw IOException("directory sync failed")
            }
        }
        assertThrows(IOException::class.java) { publish(failing, "Interrupted") }
        assertEquals(listOf("quick", identity.title, "states", root.name), locations.dropLast(1))
        assertTrue(locations.last().startsWith(".pending-"))
        assertEquals(listOf(first), store.scan().records)
        assertEquals("synthetic-state-fixture", readVerified(store, first))
    }

    @Test fun syncFailureAfterRenameDoesNotReportSuccessOrOverwritePreviousState() = withStore { store, root ->
        val first = publish(store)
        var slotSyncs = 0
        val failing = ThorQuickStateStore(File(root, "states")) { path ->
            if (path.fileName.toString() == "quick" && ++slotSyncs == 2) {
                throw IOException("rename sync failed")
            }
        }
        assertThrows(IOException::class.java) { publish(failing, "Unconfirmed") }
        assertEquals(2, slotSyncs)
        assertEquals("synthetic-state-fixture", readVerified(store, first))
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

    @Test fun incompatibleDriverAndModifiedPayloadCannotRestore() = withStore { store, root ->
        val record = publish(store)
        assertThrows(IllegalArgumentException::class.java) { store.openVerified(record, identity.copy(driver = "5".repeat(64))).close() }
        val payload = payloadFile(root, record)
        payload.writeBytes(ByteArray(record.bytes.toInt())) // Same size, different hash.
        assertThrows(IllegalArgumentException::class.java) { store.openVerified(record, identity).close() }
    }

    @Test fun restoreReadsTheFileThatWasVerifiedDespitePathReplacement() = withStore { store, root ->
        val record = publish(store)
        val payload = payloadFile(root, record)
        store.openVerified(record, identity).use { verified ->
            Files.move(payload.toPath(), File(payload.parentFile, "original.bin").toPath())
            payload.writeBytes(ByteArray(record.bytes.toInt()))
            assertEquals("synthetic-state-fixture", verified.readBytes().decodeToString())
        }
        assertThrows(IllegalArgumentException::class.java) {
            store.openVerified(record, identity).close()
        }
    }

    @Test fun onlyVerifiedDataReachesTheRestoreBackend() = withStore { store, root ->
        val record = publish(store)
        var restored: String? = null
        val backend = object : ThorStateBackend {
            override fun identity() = identity
            override fun capture(output: OutputStream) = error("Capture is outside this fixture")
            override fun restore(input: InputStream) {
                restored = input.readBytes().decodeToString()
            }
        }
        val reopenedStore = ThorQuickStateStore(File(root, "states"))
        val service = ThorQuickStateService(reopenedStore, backend)
        service.restore(record)
        assertEquals("synthetic-state-fixture", restored)
        restored = null
        payloadFile(root, record).writeBytes(ByteArray(record.bytes.toInt()))
        assertThrows(IllegalArgumentException::class.java) { service.restore(record) }
        assertNull(restored)
    }

    @Test fun duplicateMetadataAndTraversalAreRejected() = withStore { store, root ->
        val record = publish(store)
        val metadata = File(payloadFile(root, record).parentFile, "manifest.properties")
        metadata.appendText("\nschema=1\n")
        assertEquals(1, store.scan().rejected)
        assertTrue(store.scan().records.isEmpty())
        assertThrows(IllegalArgumentException::class.java) { store.openVerified(record.copy(id = "../escape"), identity).close() }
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
        val payload = payloadFile(root, record)
        val external = File(root, "other").apply { writeText("private") }
        payload.delete(); Files.createSymbolicLink(payload.toPath(), external.toPath())
        assertEquals(1, store.scan().rejected)
        assertEquals("private", external.readText())
    }

    @Test fun symlinkedGenerationIsRejected() = withStore { store, root ->
        val record = publish(store)
        val generation = payloadFile(root, record).parentFile!!
        val outside = File(root, "outside")
        assertTrue(generation.renameTo(outside))
        Files.createSymbolicLink(generation.toPath(), outside.toPath())
        assertEquals(1, store.scan().rejected)
        assertTrue(File(outside, "state.bin").isFile)
    }
}
