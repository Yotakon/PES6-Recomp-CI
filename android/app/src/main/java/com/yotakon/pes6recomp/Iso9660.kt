package com.yotakon.pes6recomp

import android.content.ContentResolver
import android.net.Uri
import android.os.ParcelFileDescriptor
import java.io.Closeable
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.channels.FileChannel

/**
 * Lector minimo de ISO 9660 (sector de 2048 B) para extraer los datos de
 * `PSP_GAME/USRDIR` sin copiar la ISO entera a la memoria.
 *
 * La lectura es posicional sobre el descriptor de SAF, asi que funciona con
 * `content://` y sin permiso de almacenamiento. No soporta UDF/CSO.
 */
class Iso9660 private constructor(
    private val channel: FileChannel,
    private val descriptor: ParcelFileDescriptor,
    private val stream: FileInputStream,
) : Closeable {

    data class Entry(
        val name: String,
        val extent: Long,
        val size: Long,
        val directory: Boolean,
    )

    private val rootExtent: Long
    private val rootSize: Long

    init {
        val pvd = readAt(16L * SECTOR, SECTOR)
        if (pvd.size < 190 || String(pvd, 1, 5, Charsets.US_ASCII) != "CD001") {
            throw IOException("no es una ISO 9660 (falta CD001 en el sector 16)")
        }
        rootExtent = le32(pvd, 156 + 2)
        rootSize = le32(pvd, 156 + 10)
        if (rootExtent <= 0 || rootSize <= 0) {
            throw IOException("ISO con directorio raiz invalido")
        }
    }

    private fun readAt(offset: Long, length: Int): ByteArray {
        if (offset < 0 || length < 0) return ByteArray(0)
        val buffer = ByteBuffer.allocate(length)
        var position = offset
        while (buffer.hasRemaining()) {
            val got = channel.read(buffer, position)
            if (got <= 0) break
            position += got
        }
        return buffer.array().copyOf(buffer.position())
    }

    private fun le32(bytes: ByteArray, offset: Int): Long {
        if (offset + 4 > bytes.size) return 0
        return (bytes[offset].toLong() and 0xFF) or
            ((bytes[offset + 1].toLong() and 0xFF) shl 8) or
            ((bytes[offset + 2].toLong() and 0xFF) shl 16) or
            ((bytes[offset + 3].toLong() and 0xFF) shl 24)
    }

    private fun list(extent: Long, size: Long): List<Entry> {
        if (size <= 0 || size > 16L * 1024 * 1024) return emptyList()
        val data = readAt(extent * SECTOR, size.toInt())
        val entries = ArrayList<Entry>()
        var offset = 0
        while (offset + 33 <= data.size) {
            val length = data[offset].toInt() and 0xFF
            if (length == 0) {
                offset = (offset / SECTOR + 1) * SECTOR
                continue
            }
            if (offset + length > data.size || length < 34) break
            val nameLength = data[offset + 32].toInt() and 0xFF
            if (offset + 33 + nameLength > data.size) break
            val rawName = String(data, offset + 33, nameLength, Charsets.US_ASCII)
            val name = rawName.substringBefore(';').trimEnd('.')
            if (name.isNotEmpty() && name != "." && name != "..") {
                entries.add(
                    Entry(
                        name = name,
                        extent = le32(data, offset + 2),
                        size = le32(data, offset + 10),
                        directory = (data[offset + 25].toInt() and 0x02) != 0,
                    )
                )
            }
            offset += length
        }
        return entries
    }

    /** Busca una ruta tipo `PSP_GAME/USRDIR/0_sound.afs`. */
    fun find(path: String): Entry? {
        var extent = rootExtent
        var size = rootSize
        var found: Entry? = null
        for (part in path.split('/').filter { it.isNotEmpty() }) {
            val entry = list(extent, size).firstOrNull {
                it.name.equals(part, ignoreCase = true)
            } ?: return null
            found = entry
            extent = entry.extent
            size = entry.size
        }
        return found
    }

    /**
     * Extrae [entry] a [destination] (temporal + rename) e informa del progreso
     * en bytes. Devuelve false si la entrada era un directorio.
     */
    fun extract(
        entry: Entry,
        destination: File,
        onProgress: (Long, Long) -> Unit = { _, _ -> },
    ): Boolean {
        if (entry.directory) return false
        destination.parentFile?.mkdirs()
        val temp = File(destination.parentFile, destination.name + ".part")
        var written = 0L
        try {
            FileOutputStream(temp).use { output ->
                var offset = 0L
                val chunk = 1 shl 20
                while (offset < entry.size) {
                    val want = minOf(chunk.toLong(), entry.size - offset).toInt()
                    val bytes = readAt(entry.extent * SECTOR + offset, want)
                    if (bytes.isEmpty()) break
                    output.write(bytes)
                    written += bytes.size
                    offset += bytes.size
                    onProgress(written, entry.size)
                }
            }
            if (written != entry.size) {
                throw IOException(
                    "lectura incompleta de ${entry.name} ($written/${entry.size})"
                )
            }
            if (destination.exists()) destination.delete()
            if (!temp.renameTo(destination)) {
                temp.copyTo(destination, overwrite = true)
                temp.delete()
            }
            return true
        } catch (e: Exception) {
            temp.delete()
            throw e
        }
    }

    override fun close() {
        try {
            stream.close()
        } catch (_: Exception) {
        }
        try {
            descriptor.close()
        } catch (_: Exception) {
        }
    }

    companion object {
        const val SECTOR = 2048

        fun open(resolver: ContentResolver, uri: Uri): Iso9660 {
            val descriptor = resolver.openFileDescriptor(uri, "r")
                ?: throw IOException("no se pudo abrir la ISO")
            val stream = FileInputStream(descriptor.fileDescriptor)
            return Iso9660(stream.channel, descriptor, stream)
        }
    }
}
