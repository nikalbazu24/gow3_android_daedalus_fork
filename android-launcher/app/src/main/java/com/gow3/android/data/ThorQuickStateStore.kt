package com.gow3.android.data

import java.io.*
import java.nio.channels.Channels
import java.nio.channels.FileChannel
import java.nio.file.Files
import java.nio.file.LinkOption
import java.nio.file.Path
import java.nio.file.StandardCopyOption
import java.nio.file.StandardOpenOption
import java.security.MessageDigest
import java.util.Properties
import java.util.UUID

/** Storage of complete native states. Never reads/writes the game's savedata. */
internal class ThorQuickStateStore(
    private val root: File,
    private val syncDirectory: (Path) -> Unit = { path ->
        FileChannel.open(path, StandardOpenOption.READ).use { it.force(true) }
    },
) {
    enum class Slot(val id: String) { QUICK("quick"), MANUAL_1("manual-1"), MANUAL_2("manual-2"), MANUAL_3("manual-3") }
    data class Identity(val title: String, val game: String, val runtime: String,
                        val aot: String, val driver: String, val stateAbi: Int = 1) {
        fun validate() {
            require(title.matches(Regex("CUSA[0-9]{5}")))
            require(listOf(game, runtime, aot, driver).all { it.matches(Regex("[0-9a-f]{64}")) })
            require(stateAbi == 1)
        }
    }
    data class Record(val id: String, val slot: Slot, val identity: Identity, val createdMs: Long,
                      val label: String, val version: String, val commit: String,
                      val sessionMs: Long, val bytes: Long, val sha256: String)
    data class Scan(val records: List<Record>, val rejected: Int)

    private fun digest(input: InputStream): String {
        val hash = MessageDigest.getInstance("SHA-256")
        val buffer = ByteArray(65536)
        while (true) {
            val size = input.read(buffer)
            if (size < 0) break
            hash.update(buffer, 0, size)
        }
        return hash.digest().joinToString("") { "%02x".format(it.toInt() and 255) }
    }

    private fun fields(r: Record) = linkedMapOf(
        "schema" to "1", "id" to r.id, "slot" to r.slot.id, "title" to r.identity.title,
        "game_sha256" to r.identity.game, "runtime_sha256" to r.identity.runtime,
        "aot_sha256" to r.identity.aot, "driver_sha256" to r.identity.driver,
        "state_abi" to r.identity.stateAbi.toString(), "created_ms" to r.createdMs.toString(),
        "label" to r.label, "thor_version" to r.version, "commit" to r.commit,
        "session_ms" to r.sessionMs.toString(), "payload_bytes" to r.bytes.toString(),
        "payload_sha256" to r.sha256)

    private fun directory(r: Record): File {
        r.identity.validate()
        require(r.id.matches(Regex("[0-9a-f-]{36}")) && UUID.fromString(r.id).toString() == r.id)
        val dir = File(root, "${r.identity.title}/${r.slot.id}/${r.id}")
        var p: File? = dir
        while (p != null && p != root.parentFile) {
            require(!Files.isSymbolicLink(p.toPath())) { "State path is a symbolic link" }; p = p.parentFile
        }
        return dir
    }

    /** Atomic publication; earlier generations are never overwritten or deleted. */
    @Synchronized fun publish(slot: Slot, identity: Identity, label: String, version: String,
                             commit: String, sessionMs: Long, budgetBytes: Long,
                             writer: (OutputStream) -> Unit): Record {
        identity.validate()
        require(label.length <= 120 && label.none { it < ' ' })
        require(version.length in 1..80 && commit.matches(Regex("[0-9a-f]{40}")))
        require(sessionMs >= 0 && budgetBytes > 0)
        val id = UUID.randomUUID().toString()
        val initial = Record(id, slot, identity, System.currentTimeMillis(), label, version, commit, sessionMs, 0, "")
        val target = directory(initial)
        require(!target.exists())
        val parent = target.parentFile!!
        if (!parent.isDirectory && !parent.mkdirs()) throw IOException("Cannot create state directory")
        // Persist the ancestry of this slot before any generation can refer to it.
        val rootParent = root.toPath().toAbsolutePath().normalize().parent
        var ancestor = parent.toPath().toAbsolutePath().normalize()
        while (true) {
            syncDirectory(ancestor)
            if (ancestor == rootParent || ancestor.parent == null) break
            ancestor = ancestor.parent
        }
        val pending = Files.createTempDirectory(parent.toPath(), ".pending-").toFile()
        try {
            val payload = File(pending, "state.bin")
            var bytes = 0L
            FileOutputStream(payload).use { file ->
                val bounded = object : OutputStream() {
                    override fun write(value: Int) { write(byteArrayOf(value.toByte()), 0, 1) }
                    override fun write(buffer: ByteArray, offset: Int, count: Int) {
                        if (count < 0 || count.toLong() > budgetBytes - bytes) throw IOException("State exceeds storage budget")
                        file.write(buffer, offset, count); bytes += count
                    }
                    override fun flush() = file.flush()
                }
                writer(bounded)
                require(bytes > 0) { "Empty native state" }
                file.fd.sync()
            }
            val record = initial.copy(bytes = bytes, sha256 = payload.inputStream().use(::digest))
            FileOutputStream(File(pending, "manifest.properties")).use { file ->
                Properties().apply { fields(record).forEach { (k, v) -> setProperty(k, v) } }.store(file, "THOR native state v1")
                file.fd.sync()
            }
            // Persist the file names inside the generation before publishing it.
            syncDirectory(pending.toPath())
            Files.move(pending.toPath(), target.toPath(), StandardCopyOption.ATOMIC_MOVE)
            // A failed sync leaves the outcome of the rename uncertain after a
            // power loss. Never report success or overwrite an older generation.
            syncDirectory(parent.toPath())
            return record
        } finally {
            // Only this operation's unpublished temporary directory, never a generation.
            if (pending.exists()) pending.deleteRecursively()
        }
    }

    private fun read(dir: File): Record {
        require(!Files.isSymbolicLink(dir.toPath()) && dir.isDirectory) { "Invalid state generation" }
        val manifest = File(dir, "manifest.properties")
        require(!Files.isSymbolicLink(manifest.toPath()) && manifest.length() in 1..65536)
        val properties = object : Properties() {
            override fun put(key: Any, value: Any): Any? {
                require(!containsKey(key)) { "Duplicate state metadata" }; return super.put(key, value)
            }
        }
        manifest.inputStream().use { properties.load(it) }
        fun field(key: String) = properties.getProperty(key) ?: error("Missing state metadata")
        require(field("schema") == "1")
        val identity = Identity(field("title"), field("game_sha256"), field("runtime_sha256"),
            field("aot_sha256"), field("driver_sha256"), field("state_abi").toInt())
        val record = Record(field("id"), Slot.entries.single { it.id == field("slot") }, identity,
            field("created_ms").toLong(), field("label"), field("thor_version"), field("commit"),
            field("session_ms").toLong(), field("payload_bytes").toLong(), field("payload_sha256"))
        require(directory(record).absoluteFile == dir.absoluteFile && properties.stringPropertyNames() == fields(record).keys)
        require(record.createdMs > 0 && record.sessionMs >= 0 && record.bytes > 0)
        require(record.label.length <= 120 && record.label.none { it < ' ' })
        require(record.version.length in 1..80 && record.commit.matches(Regex("[0-9a-f]{40}")))
        require(record.sha256.matches(Regex("[0-9a-f]{64}")))
        val payload = File(dir, "state.bin")
        require(!Files.isSymbolicLink(payload.toPath()) && payload.isFile && payload.length() == record.bytes)
        return record
    }

    /** Catalog reads only small manifests and file sizes, not multi-GB state payloads. */
    @Synchronized fun scan(): Scan {
        val records = mutableListOf<Record>(); var rejected = 0
        if (!root.exists()) return Scan(records, rejected)
        require(!Files.isSymbolicLink(root.toPath()))
        root.listFiles().orEmpty().filter { it.isDirectory && !Files.isSymbolicLink(it.toPath()) }.forEach { title ->
            Slot.entries.forEach { slot ->
                val parent = File(title, slot.id)
                if (!Files.isSymbolicLink(parent.toPath())) parent.listFiles().orEmpty().filter { !it.name.startsWith(".pending-") }.forEach { dir ->
                    runCatching { read(dir) }.onSuccess { records += it }.onFailure { rejected++ }
                }
            }
        }
        return Scan(records.sortedByDescending { it.createdMs }, rejected)
    }

    /** Verify the open file and rewind it for the backend. The caller closes it. */
    @Synchronized fun openVerified(record: Record, expected: Identity): InputStream {
        expected.validate()
        val dir = directory(record)
        val actual = read(dir)
        require(actual == record && actual.identity == expected) { "Incompatible state" }
        val payload = File(dir, "state.bin")
        val channel = Files.newByteChannel(payload.toPath(), StandardOpenOption.READ, LinkOption.NOFOLLOW_LINKS)
        try {
            require(channel.size() == record.bytes) { "State size mismatch" }
            val input = Channels.newInputStream(channel)
            require(digest(input) == record.sha256) { "State checksum mismatch" }
            channel.position(0)
            return input
        } catch (failure: Throwable) {
            runCatching { channel.close() }.onFailure(failure::addSuppressed)
            throw failure
        }
    }
}

/** No runtime shipped so far implements this contract. Capability is never inferred
 * from an APK version, a save-file directory or a menu button. */
internal interface ThorStateBackend {
    fun identity(): ThorQuickStateStore.Identity?
    fun capture(output: OutputStream)
    fun restore(input: InputStream)
}
internal object ThorUnavailableStateBackend : ThorStateBackend {
    override fun identity(): ThorQuickStateStore.Identity? = null
    override fun capture(output: OutputStream): Unit = error("Native state capture unavailable")
    override fun restore(input: InputStream): Unit = error("Native state restore unavailable")
}

internal class ThorQuickStateService(private val store: ThorQuickStateStore, private val backend: ThorStateBackend) {
    fun save(slot: ThorQuickStateStore.Slot, label: String, version: String, commit: String,
             sessionMs: Long, budgetBytes: Long): ThorQuickStateStore.Record {
        val identity = backend.identity() ?: error("Native state capture unavailable")
        return store.publish(slot, identity, label, version, commit, sessionMs, budgetBytes, backend::capture)
    }
    fun restore(record: ThorQuickStateStore.Record) {
        val identity = backend.identity() ?: error("Native state restore unavailable")
        store.openVerified(record, identity).use(backend::restore)
    }
}
