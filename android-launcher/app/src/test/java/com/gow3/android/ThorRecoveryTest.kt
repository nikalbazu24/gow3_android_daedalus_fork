package com.gow3.android

import com.gow3.android.data.LogArchive
import com.gow3.android.data.SaveArchive
import org.junit.Assert.*
import org.junit.Test
import java.io.File
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream
import java.util.zip.ZipFile

class ThorRecoveryTest {
    @Test fun `diagnostics export works before runtime installation`() {
        val root=java.nio.file.Files.createTempDirectory("thor-test").toFile()
        try {
            val target=File(root,"export.zip")
            LogArchive.pack(File(root,"gow3port/logs"),target,true,mapOf("diagnostics/arm64-prepare.log" to "install failed"))
            ZipFile(target).use { assertEquals("install failed",it.getInputStream(it.getEntry("diagnostics/arm64-prepare.log")).reader().readText()) }
        } finally {root.deleteRecursively()}
    }
    @Test fun `backup failure preserves active saves`() {
        val root=java.nio.file.Files.createTempDirectory("thor-test").toFile()
        try {
            val savedata=File(root,"savedata").apply {mkdirs()}
            val save=File(savedata,"progress.dat").apply {writeText("valuable progress")}
            val blocked=File(root,"backup").apply {writeText("not a directory")}
            assertThrows(java.io.IOException::class.java) {SaveArchive.backupExisting(savedata,blocked)}
            assertEquals("valuable progress",save.readText())
        } finally {root.deleteRecursively()}
    }
    @Test fun `backup preserves bytes before import`() {
        val root=java.nio.file.Files.createTempDirectory("thor-test").toFile()
        try {
            val saves=File(root,"savedata/1/CUSA01623").apply {mkdirs()}
            File(saves,"SAVE").writeBytes(byteArrayOf(0,1,-1,42))
            val backup=SaveArchive.backupExisting(File(root,"savedata"),File(root,"backups"))!!
            assertArrayEquals(File(saves,"SAVE").readBytes(),File(backup,"1/CUSA01623/SAVE").readBytes())
        } finally {root.deleteRecursively()}
    }
    @Test fun `changed archive cannot escape on second read`() {
        val bytes=ByteArrayOutputStream()
        ZipOutputStream(bytes).use {it.putNextEntry(ZipEntry("savedata/../../victim"));it.write(42);it.closeEntry()}
        val root=java.nio.file.Files.createTempDirectory("thor-test").toFile()
        try {
            assertThrows(IllegalArgumentException::class.java) {SaveArchive.extract(ByteArrayInputStream(bytes.toByteArray()),File(root,"staging"))}
            assertFalse(File(root,"victim").exists())
        } finally {root.deleteRecursively()}
    }
    @Test fun `native capabilities remain enabled in independent package`() {
        assertEquals("com.thor.gow3.android",BuildConfig.APPLICATION_ID)
        assertTrue(ro.cobrabm.fexdroid.RuntimeVariant.nativeAot())
        assertTrue(ro.cobrabm.fexdroid.RuntimeVariant.bionic())
    }
}
