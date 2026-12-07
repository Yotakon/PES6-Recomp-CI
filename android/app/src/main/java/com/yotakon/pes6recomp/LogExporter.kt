package com.yotakon.pes6recomp

import android.content.ContentValues
import android.content.Context
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.provider.MediaStore
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Copia el log del host nativo (filesDir/pes6.log) a Descargas/PES6Recomp_log.txt
 * cada pocos segundos y al cerrar, para poder enviarlo sin adb.
 * Android 10+: MediaStore (sin permisos). Android 8-9: carpeta de la app.
 */
class LogExporter(private val context: Context, private val status: () -> String) {

    @Volatile private var running = false
    private var thread: Thread? = null
    private var uri: Uri? = null
    private val started = SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(Date())

    fun start() {
        if (running) return
        running = true
        thread = Thread({
            while (running) {
                flush()
                try {
                    Thread.sleep(3000)
                } catch (_: InterruptedException) {
                    break
                }
            }
        }, "pes6-log").apply {
            isDaemon = true
            start()
        }
    }

    fun stop() {
        running = false
        thread?.interrupt()
        flush()
    }

    @Synchronized
    fun flush() {
        try {
            val text = buildString {
                append("PES 6 Recomp 1.0.0 - log iniciado $started\n")
                append("Dispositivo: ${Build.MANUFACTURER} ${Build.MODEL}, Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT}), ${Build.SUPPORTED_ABIS.joinToString()}\n")
                append("Estado: ${status()}\n")
                append("----\n")
                val file = File(context.filesDir, "pes6.log")
                if (file.exists()) {
                    val max = 1_000_000L
                    file.inputStream().use { input ->
                        if (file.length() > max) {
                            input.skip(file.length() - max)
                            append("[...recortado...]\n")
                        }
                        append(input.readBytes().toString(Charsets.UTF_8))
                    }
                }
            }
            write(text.toByteArray(Charsets.UTF_8))
        } catch (_: Throwable) {
        }
    }

    private fun write(data: ByteArray) {
        if (Build.VERSION.SDK_INT >= 29) {
            val resolver = context.contentResolver
            val target = uri ?: run {
                val values = ContentValues().apply {
                    put(MediaStore.Downloads.DISPLAY_NAME, "PES6Recomp_log.txt")
                    put(MediaStore.Downloads.MIME_TYPE, "text/plain")
                    put(MediaStore.Downloads.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS)
                }
                resolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values)
            } ?: return
            uri = target
            resolver.openOutputStream(target, "wt")?.use { it.write(data) }
        } else {
            val dir = context.getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS) ?: return
            dir.mkdirs()
            File(dir, "PES6Recomp_log.txt").writeBytes(data)
        }
    }
}
