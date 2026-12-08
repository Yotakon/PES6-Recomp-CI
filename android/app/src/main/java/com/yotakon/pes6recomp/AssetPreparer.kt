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
 * Prepara los datos de PES 6 en el almacenamiento privado de la app
 * (`filesDir/assets`). El unico origen admitido es una carpeta SAF
 * (normalmente `PSP_GAME/USRDIR`) o una ISO 9660 de PSP.
 *
 * El ELF descifrado viaja dentro del APK (`assets/pes6_EBOOT.ELF`) y se copia
 * aqui la primera vez; la ISO de PES 6 solo trae el EBOOT cifrado.
 */
object AssetPreparer {

    const val ELF_NAME = "pes6_EBOOT.ELF"

    /** Ficheros que el HLE abre con ruta relativa `assets/...`. */
    // Un *_text.afs por idioma del menu (English, Francais, Deutsch, Italiano, Espanol):
    // el juego abre el del idioma elegido; si falta, se queda reintentando.
    val REQUIRED = listOf(
        "0_sound.afs", "0_text.afs", "e_text.afs", "f_text.afs", "g_text.afs",
        "i_text.afs", "s_text.afs", "over.afs",
    )

    /** Opcionales: si aparecen se copian (intro/video). */
    val OPTIONAL = listOf("pes6.pmf", "j_text.afs")

    data class Result(
        val ok: Boolean,
        val message: String,
        val missing: List<String> = emptyList(),
    )

    fun assetsDir(context: Context): File = File(Storage.root(context), "assets")

    fun elfFile(context: Context): File = File(assetsDir(context), ELF_NAME)

    fun hasAssets(context: Context): Boolean = missingAssets(context).isEmpty()

    fun missingAssets(context: Context): List<String> {
        val dir = assetsDir(context)
        val missing = ArrayList<String>()
        for (name in REQUIRED) {
            val file = File(dir, name)
            if (!file.isFile || file.length() == 0L) missing.add(name)
        }
        val elf = elfFile(context)
        if (!elf.isFile || elf.length() == 0L) missing.add(ELF_NAME)
        return missing
    }

    /**
     * Copia el ELF descifrado que viene en el APK si aun no esta instalado.
     * Devuelve true si al final existe.
     */
    fun ensureBundledElf(context: Context, onProgress: (String) -> Unit = {}): Boolean {
        val dest = elfFile(context)
        if (dest.isFile && dest.length() > 0L) return true
        dest.parentFile?.mkdirs()
        onProgress("Instalando ELF del juego...")
        return try {
            context.assets.open(ELF_NAME).use { input ->
                copyToFile(input, dest)
            }
            dest.length() > 0L
        } catch (_: Exception) {
            false
        }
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
        for (name in REQUIRED + OPTIONAL) wanted[name] = name
        val found = HashMap<String, Uri>()

        fun pushChildren(parent: String, depth: Int) {
            if (depth > 8) return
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
            } catch (_: Exception) {
                null
            }
            cursor?.use { c ->
                while (c.moveToNext()) {
                    val docId = c.getString(0) ?: continue
                    val name = (c.getString(1) ?: continue).lowercase()
                    val mime = c.getString(2) ?: ""
                    if (mime == DocumentsContract.Document.MIME_TYPE_DIR) {
                        pushChildren(docId, depth + 1)
                        continue
                    }
                    val target = when {
                        wanted.containsKey(name) -> wanted[name]
                        name == "pes6_over.afs" -> "over.afs"
                        name == "eboot.elf" -> ELF_NAME
                        else -> null
                    } ?: continue
                    if (!found.containsKey(target)) {
                        found[target] =
                            DocumentsContract.buildDocumentUriUsingTree(treeUri, docId)
                    }
                }
            }
        }
        pushChildren(root, 0)

        if (found.isEmpty()) {
            return Result(
                false,
                "La carpeta no contiene 0_sound.afs / 0_text.afs / e_text.afs / over.afs",
            )
        }

        val dest = assetsDir(context)
        dest.mkdirs()
        var needed = 0L
        for ((name, uri) in found) {
            val file = File(dest, name)
            val size = displaySize(resolver, uri) ?: 0L
            if (!(file.isFile && size > 0L && file.length() == size)) needed += size
        }
        checkSpace(dest, needed)?.let { return Result(false, it) }

        for ((name, uri) in found) {
            val target = File(dest, name)
            val size = displaySize(resolver, uri)
            if (target.isFile && size != null && target.length() == size) {
                onProgress("$name ya estaba copiado")
                continue
            }
            onProgress("Copiando $name...")
            var lastReport = 0L
            copyDocument(resolver, uri, target) { copied ->
                if (copied - lastReport > 32L * 1024 * 1024) {
                    lastReport = copied
                    onProgress("Copiando $name: ${copied / (1024 * 1024)} MB")
                }
            }
        }

        ensureBundledElf(context, onProgress)
        val missing = missingAssets(context)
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
        val wanted = LinkedHashMap<String, String>()
        for (name in REQUIRED + OPTIONAL) wanted[name] = name
        // La ISO de PES 6 usa over.afs; otros volcados lo llaman pes6_over.afs.
        wanted["pes6_over.afs"] = "over.afs"

        Iso9660.open(context.contentResolver, isoUri).use { iso ->
            val entries = LinkedHashMap<String, Iso9660.Entry>()
            for ((source, target) in wanted) {
                if (entries.containsKey(target)) continue
                val path = "PSP_GAME/USRDIR/$source"
                val entry = iso.find(path) ?: continue
                if (!entry.directory) entries[target] = entry
            }
            if (entries.isEmpty()) {
                return Result(
                    false,
                    "La ISO no contiene PSP_GAME/USRDIR (¿es una ISO de PSP?)",
                )
            }

            var needed = 0L
            for ((name, entry) in entries) {
                val file = File(dest, name)
                if (!(file.isFile && file.length() == entry.size)) needed += entry.size
            }
            checkSpace(dest, needed)?.let { return Result(false, it) }

            val missing = ArrayList<String>()
            for (name in REQUIRED) {
                val entry = entries[name]
                if (entry == null) {
                    missing.add(name)
                    continue
                }
                val target = File(dest, name)
                if (target.isFile && target.length() == entry.size) {
                    onProgress("$name ya estaba extraido")
                    continue
                }
                onProgress("Extrayendo $name (${entry.size / (1024 * 1024)} MB)...")
                var lastReport = 0L
                iso.extract(entry, target) { copied, total ->
                    if (copied - lastReport > 32L * 1024 * 1024 || copied == total) {
                        lastReport = copied
                        val pct = if (total > 0) copied * 100 / total else 0
                        onProgress("Extrayendo $name: $pct%")
                    }
                }
            }

            for (name in OPTIONAL) {
                val entry = entries[name] ?: continue
                val target = File(dest, name)
                if (target.isFile && target.length() == entry.size) continue
                onProgress("Extrayendo $name...")
                iso.extract(entry, target)
            }

            if (!ensureBundledElf(context, onProgress)) missing.add(ELF_NAME)
            return if (missing.isEmpty()) {
                Result(true, "ISO extraida en ${dest.absolutePath}")
            } else {
                Result(
                    false,
                    "La ISO no contiene: ${missing.joinToString(", ")}",
                    missing,
                )
            }
        }
    }

    private fun checkSpace(dest: File, needed: Long): String? {
        if (needed <= 0L) return null
        val usable = try {
            dest.usableSpace
        } catch (_: Exception) {
            0L
        }
        val margin = 64L * 1024 * 1024
        return if (usable > 0L && needed + margin > usable) {
            "Espacio insuficiente: hacen falta ${(needed + margin) / (1024 * 1024)} MB " +
                "y quedan ${usable / (1024 * 1024)} MB libres"
        } else {
            null
        }
    }

    private fun copyDocument(
        resolver: ContentResolver,
        uri: Uri,
        target: File,
        onBytes: (Long) -> Unit = {},
    ) {
        val input: InputStream = resolver.openInputStream(uri)
            ?: throw IOException("no se pudo abrir $uri")
        input.use { copyToFile(it, target, onBytes) }
    }

    private fun copyToFile(
        input: InputStream,
        target: File,
        onBytes: (Long) -> Unit = {},
    ) {
        val temp = File(target.parentFile, target.name + ".part")
        var copied = 0L
        try {
            temp.outputStream().use { output ->
                val buffer = ByteArray(1 shl 20)
                while (true) {
                    val read = input.read(buffer)
                    if (read <= 0) break
                    output.write(buffer, 0, read)
                    copied += read
                    onBytes(copied)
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
        } catch (_: Exception) {
            null
        }
    }
}
