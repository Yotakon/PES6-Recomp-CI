package com.yotakon.pes6recomp

import android.content.Context
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

/** Empaqueta el corpus generado para subirlo como asset de una release. */
object CorpusZip {

    fun zipDirectory(sourceDir: File, output: File): Long {
        require(sourceDir.isDirectory) { "no existe el directorio ${sourceDir.path}" }
        val files = sourceDir.walkTopDown().filter { it.isFile }.sortedBy { it.path }.toList()
        ZipOutputStream(BufferedOutputStream(FileOutputStream(output))).use { zip ->
            for (file in files) {
                val name = file.relativeTo(sourceDir).invariantSeparatorsPath
                zip.putNextEntry(ZipEntry(name))
                BufferedInputStream(FileInputStream(file)).use { input -> input.copyTo(zip) }
                zip.closeEntry()
            }
        }
        return output.length()
    }

    fun directorySize(dir: File): Long =
        dir.walkTopDown().filter { it.isFile }.sumOf { it.length() }

    fun clearGenerated(dir: File) {
        if (!dir.isDirectory) return
        dir.listFiles()?.forEach {
            if (it.isDirectory) it.deleteRecursively() else it.delete()
        }
    }

    fun appDescription(): String {
        val runtime = Runtime.getRuntime()
        val mb = 1024 * 1024
        return "RAM libre: ${(runtime.freeMemory() / mb)} MB / max ${(runtime.maxMemory() / mb)} MB"
    }

    @Suppress("unused")
    fun copyToFile(context: Context, source: java.io.InputStream, target: File) {
        target.parentFile?.mkdirs()
        BufferedOutputStream(FileOutputStream(target)).use { out -> source.copyTo(out) }
    }
}
