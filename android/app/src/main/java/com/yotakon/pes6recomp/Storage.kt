package com.yotakon.pes6recomp

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import android.os.Environment
import java.io.File

/**
 * Carpeta de trabajo de la app: PES6Recomp en la raiz del almacenamiento
 * (assets/ con los datos de la ISO y logs/ con los registros). Si no hay
 * permiso de acceso a todos los archivos se usa el almacenamiento privado.
 */
object Storage {
    const val FOLDER = "PES6Recomp"

    fun hasAllFiles(context: Context): Boolean =
        if (Build.VERSION.SDK_INT >= 30) {
            Environment.isExternalStorageManager()
        } else {
            context.checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) ==
                PackageManager.PERMISSION_GRANTED
        }

    fun root(context: Context): File {
        if (hasAllFiles(context)) {
            try {
                val dir = File(Environment.getExternalStorageDirectory(), FOLDER)
                if (dir.isDirectory || dir.mkdirs()) return dir
            } catch (_: Throwable) {
            }
        }
        return context.filesDir
    }

    fun logsDir(context: Context): File = File(root(context), "logs").also { it.mkdirs() }
}
