package com.yotakon.pes6recomp

import android.content.ContentResolver
import android.content.Context
import android.database.Cursor
import android.net.Uri
import android.provider.DocumentsContract
import android.provider.OpenableColumns
import java.io.File
import java.io.IOException
import java.io.InputStream

/**
 * Copia/extrae los datos necesarios para jugar al almacenamiento privado de la
 * app (`filesDir/assets`). Acepta una carpeta SAF (normalmente
 * `PSP_GAME/USRDIR`), una ISO 9660 o un ELF suelto. Nunca escribe en la SDCard.
 */
object AssetPreparer {

    const val ELF_NAME = "pes6_EBOOT.ELF"

    /** Nombres destino que espera el HLE (translate() de hle_core.cpp). */
    val REQUIRED = listOf("0_sound.afs", "0_text.afs", "e_text.afs", "pes6.pmf", "over.afs")

    data class Result(
        val ok: Boolean,
        val message: String,
        val missing: List<String> = emptyList(),
    )

    fun assetsDir(context: Context): File = File(context.filesDir, "assets")

    fun elfFile(context: Context): File = File(assetsDir(context), ELF_NAME)

    fun missingAssets(context: Context): List<String> {
        val dir = assetsDir(context)
        return REQUIRED.filter { !File(dir, it).isFile || File(dir, it).length() == 0L }
    }

    fun hasElf(context: Context): Boolean {
        val file = elfFile(context)
        return file.isFile && file.length() > 0L
    }

    /** Reutiliza el ELF que ya copio la pestana "Generar" de la app. */
    fun adoptBuilderElf(context: Context): Boolean {
        val source = File(context.filesDir, ELF_NAME)
        if (!source.isFile || source.length() == 0L) return false
        val target = elfFile(context)
        if (target.isFile && target.length() == source.length()) return true
        target.parentFile?.mkdirs()
        source.copyTo(target, overwrite = true)
        return true
    }

    /** Copia recursivamente los ficheros conocidos de un arbol SAF. */
    fun prepareFromTree(
        context: Context,
        treeUri: Uri,
        onProgress: (String) -> Unit,
    ): Result {
        val resolver = context.contentResolver
        val root = DocumentsContract.getTreeDocumentId(treeUri)
        val wanted = HashMap<String, String>()
        for (name in REQUIRED) wanted[name] = name
        val found = HashMap<String, Uri>()

        fun walk(parent: String, depth: Int) {
            if (depth > 6 || found.size >= REQUIRED.size + 1) return
            val childrenUri =
                DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, parent)
            val cursor: Cursor? = try {
                resolver.query(
                    childrenUri,
                    arrayOf(
                        DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                        DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                        DocumentsContract.Document.COLUMN_MIME_TYPE,
                    ),
                    null, null, null,
                )
            } catch (e: Exception) {
                null
            }
            cursor?.use { c ->
                while (c.moveToNext() && found.size < REQUIRED.size + 1) {
                    val docId = c.getString(0) ?: continue
                    val name = (c.getString(1) ?: continue).lowercase()
                    val mime = c.getString(2) ?: ""
                    if (mime == DocumentsContract.Document.MIME_TYPE_DIR) {
                        walk(docId, depth + 1)
                        continue
                    }
                    val target = when {
                        wanted.containsKey(name) -> wanted[name]
                        name == "pes6_over.afs" -> "over.afs"
                        name == ELF_NAME.lowercase() || name == "eboot.elf" -> ELF_NAME
                        else -> null
                    } ?: continue
                    val uri = DocumentsContract.buildDocumentUriUsingTree(treeUri, docId)
                    found[target] = uri
                }
            }
        }
        walk(root, 0)

        if (found.isEmpty()) {
            return Result(false, "La carpeta no contiene 0_sound.afs / 0_text.afs / over.afs")
        }

        val dest = assetsDir(context)
        dest.mkdirs()
        var lastReport = 0L
        for ((name, uri) in found) {
            val target = File(dest, name)
            val size = displaySize(resolver, uri)
            if (target.isFile && size != null && target.length() == size) {
                onProgress("$name ya estaba copiado")
                continue
            }
            onProgress("Copiando $name...")
            copyDocument(resolver, uri, target) { copied ->
                if (copied - lastReport > 32L * 1024 * 1024) {
                    lastReport = copied
                    onProgress("Copiando $name: ${copied / (1024 * 1024)} MB")
                }
            }
            lastReport = 0L
        }

        val missing = missingAssets(context) + if (hasElf(context)) emptyList() else listOf(ELF_NAME)
        return if (missing.isEmpty()) {
            Result(true, "Datos copiados en ${dest.absolutePath}")
        } else {
            Result(false, "Faltan ficheros: ${missing.joinToString(", ")}", missing)
        }
    }

    /** Extrae de una ISO 9660 solo las entradas que necesita el juego. */
    fun prepareFromIso(
        context: Context,
        isoUri: Uri,
        onProgress: (String) -> Unit,
    ): Result {
        val dest = assetsDir(context)
        dest.mkdirs()
        Iso9660.open(context.contentResolver, isoUri).use { iso ->
            val missing = ArrayList<String>()
            for (name in REQUIRED) {
                val candidates = if (name == "over.afs")
                    listOf("PSP_GAME/USRDIR/over.afs", "PSP_GAME/USRDIR/pes6_over.afs")
                else listOf("PSP_GAME/USRDIR/$name")
                val entry = candidates.firstNotNullOfOrNull { iso.find(it) }
                if (entry == null) {
                    missing.add(name)
                    continue
                }
                val target = File(dest, name)
                if (target.isFile && target.length() == entry.size) {
                    onProgress("$name ya estaba extraido")
                    continue
                }
                onProgress("Extrayendo $name...")
                var lastReport = 0L
                iso.extract(entry, target) { copied, total ->
                    if (copied - lastReport > 32L * 1024 * 1024 || copied == total) {
                        lastReport = copied
                        val pct = if (total > 0) copied * 100 / total else 0
                        onProgress("Extrayendo $name: $pct%")
                    }
                }
            }
            val elfEntry = iso.find("PSP_GAME/SYSDIR/EBOOT.ELF")
            if (elfEntry != null) {
                val target = elfFile(context)
                if (!target.isFile || target.length() != elfEntry.size) {
                    onProgress("Extrayendo ELF descifrado...")
                    iso.extract(elfEntry, target)
                }
            } else if (!hasElf(context)) {
                missing.add(ELF_NAME)
            }
            return if (missing.isEmpty()) {
                Result(true, "ISO extraida en ${dest.absolutePath}")
            } else {
                Result(
                    false,
                    "La ISO no contiene: ${missing.joinToString(", ")}. " +
                        "Para el ELF usa la pestana Generar o elige un EBOOT.ELF descifrado.",
                    missing,
                )
            }
        }
    }

    fun installElf(context: Context, uri: Uri, onProgress: (String) -> Unit): Result {
        val target = elfFile(context)
        target.parentFile?.mkdirs()
        onProgress("Copiando ELF...")
        copyDocument(context.contentResolver, uri, target)
        return if (target.length() > 0L) {
            Result(true, "ELF instalado: ${target.length()} B")
        } else {
            Result(false, "El ELF copiado esta vacio")
        }
    }

    private fun copyDocument(
        resolver: ContentResolver,
        uri: Uri,
        target: File,
        onBytes: (Long) -> Unit = {},
    ) {
        val temp = File(target.parentFile, target.name + ".part")
        var copied = 0L
        try {
            val input: InputStream = resolver.openInputStream(uri)
                ?: throw IOException("no se pudo abrir $uri")
            input.use { source ->
                temp.outputStream().use { output ->
                    val buffer = ByteArray(1 shl 20)
                    while (true) {
                        val read = source.read(buffer)
                        if (read <= 0) break
                        output.write(buffer, 0, read)
                        copied += read
                        onBytes(copied)
                    }
                }
            }
            if (target.exists()) target.delete()
            if (!temp.renameTo(target)) {
                temp.copyTo(target, overwrite = true)
                temp.delete()
            }
        } catch (e: Exception) {
            temp.delete()
            throw e
        }
    }

    private fun displaySize(resolver: ContentResolver, uri: Uri): Long? {
        return try {
            resolver.query(uri, arrayOf(OpenableColumns.SIZE), null, null, null)?.use { c ->
                if (c.moveToFirst() && !c.isNull(0)) c.getLong(0) else null
            }
        } catch (e: Exception) {
            null
        }
    }
}
