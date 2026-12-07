package com.yotakon.pes6recomp

import android.app.AlertDialog
import android.content.Intent
import android.graphics.Color
import android.net.Uri
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.widget.FrameLayout
import android.widget.TextView
import org.libsdl.app.SDLActivity
import java.util.concurrent.Executors

/**
 * Modo "jugar": SDLActivity crea la ventana y su superficie Vulkan; el hilo
 * nativo (libpes6play.so) ejecuta el Presenter y el scheduler del juego.
 *
 * Los datos se copian a filesDir/assets desde una carpeta SAF o una ISO. Esta
 * activity no escribe nunca en almacenamiento compartido.
 */
class PlayActivity : SDLActivity() {

    companion object {
        private const val REQ_TREE = 4101
        private const val REQ_ISO = 4102
        private const val REQ_ELF = 4103

        init {
            // SDLActivity tambien las carga; aqui se asegura el orden para que
            // el overlay pueda llamar a nativeSetButtons nada mas crearse.
            try {
                System.loadLibrary("SDL3")
                System.loadLibrary("pes6play")
            } catch (_: Throwable) {
            }
        }

        @JvmStatic external fun nativeStartGame(baseDir: String)
        @JvmStatic external fun nativeSetButtons(mask: Int)
        @JvmStatic external fun nativeStop()
        @JvmStatic external fun nativeStatus(): String
        @JvmStatic external fun nativeHasGame(): Boolean
    }

    private val handler = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()
    private var padView: TouchPadView? = null
    private var statusView: TextView? = null
    private var running = false

    override fun getLibraries(): Array<String> = arrayOf("SDL3", "pes6play")

    override fun getMainFunction(): String = "SDL_main"

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        setupOverlays()
        handler.post(pollStatus)
        handler.postDelayed({ prepareOrStart() }, 600)
    }

    private fun setupOverlays() {
        val content = findViewById<ViewGroup>(android.R.id.content) ?: return
        val pad = TouchPadView(this)
        content.addView(
            pad,
            FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT,
            ),
        )
        padView = pad

        val status = TextView(this).apply {
            setTextColor(Color.WHITE)
            setBackgroundColor(0x99000000.toInt())
            textSize = 14f
            setPadding(24, 12, 24, 12)
            gravity = Gravity.CENTER
            isClickable = false
            isFocusable = false
            text = "Preparando..."
        }
        val params = FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.TOP or Gravity.CENTER_HORIZONTAL,
        )
        params.topMargin = 20
        content.addView(status, params)
        statusView = status
    }

    private fun setStatus(text: String) {
        handler.post {
            statusView?.text = text
            statusView?.visibility = View.VISIBLE
        }
    }

    private val pollStatus = object : Runnable {
        override fun run() {
            if (isFinishing || isDestroyed) return
            val text = try {
                nativeStatus()
            } catch (_: Throwable) {
                ""
            }
            if (text.isNotEmpty() && text != statusView?.text) {
                statusView?.text = text
                statusView?.visibility =
                    if (text.startsWith("Ejecutando")) View.GONE else View.VISIBLE
                if (text.startsWith("Error") || text.startsWith("PC sin") ||
                    text.startsWith("Parada") || text.startsWith("Scheduler") ||
                    text.startsWith("El hilo")
                ) {
                    running = false
                }
            }
            if (++logTick % 10 == 0) exportLog()
            handler.postDelayed(this, 500)
        }
    }

    private var logTick = 0

    /**
     * Copia filesDir/pes6.log a Descargas/pes6_log.txt (visible en el gestor de
     * archivos, sin permisos en Android 10+). Android no permite escribir en la
     * raiz del almacenamiento, Descargas es lo mas accesible.
     */
    private fun exportLog() {
        worker.execute {
            try {
                val src = java.io.File(filesDir, "pes6.log")
                if (!src.isFile) return@execute
                val header = "PES6-Recomp ${android.os.Build.MANUFACTURER} " +
                    "${android.os.Build.MODEL} Android ${android.os.Build.VERSION.RELEASE} " +
                    "(SDK ${android.os.Build.VERSION.SDK_INT})\n"
                val name = "pes6_log.txt"
                if (android.os.Build.VERSION.SDK_INT >= 29) {
                    val collection = android.provider.MediaStore.Downloads.EXTERNAL_CONTENT_URI
                    val resolver = contentResolver
                    var uri: Uri? = null
                    resolver.query(
                        collection, arrayOf(android.provider.MediaStore.Downloads._ID),
                        "${android.provider.MediaStore.Downloads.DISPLAY_NAME}=? AND " +
                            "${android.provider.MediaStore.Downloads.RELATIVE_PATH} LIKE ?",
                        arrayOf(name, "Download%"), null,
                    )?.use { c ->
                        if (c.moveToFirst()) {
                            uri = android.content.ContentUris.withAppendedId(collection, c.getLong(0))
                        }
                    }
                    if (uri == null) {
                        val values = android.content.ContentValues().apply {
                            put(android.provider.MediaStore.Downloads.DISPLAY_NAME, name)
                            put(android.provider.MediaStore.Downloads.MIME_TYPE, "text/plain")
                            put(
                                android.provider.MediaStore.Downloads.RELATIVE_PATH,
                                android.os.Environment.DIRECTORY_DOWNLOADS,
                            )
                        }
                        uri = resolver.insert(collection, values)
                    }
                    val target = uri ?: return@execute
                    resolver.openOutputStream(target, "wt")?.use { out ->
                        out.write(header.toByteArray())
                        src.inputStream().use { it.copyTo(out) }
                    }
                } else {
                    val dir = android.os.Environment.getExternalStoragePublicDirectory(
                        android.os.Environment.DIRECTORY_DOWNLOADS,
                    )
                    dir.mkdirs()
                    java.io.File(dir, name).outputStream().use { out ->
                        out.write(header.toByteArray())
                        src.inputStream().use { it.copyTo(out) }
                    }
                }
            } catch (_: Throwable) {
            }
        }
    }

    private fun prepareOrStart() {
        if (isFinishing) return
        worker.execute {
            val missing = AssetPreparer.missingAssets(this)
            val noElf = !AssetPreparer.hasElf(this)
            runOnUiThread {
                if (missing.isEmpty() && !noElf) {
                    startGame()
                } else {
                    showDataDialog(missing, noElf)
                }
            }
        }
    }

    private fun startGame() {
        if (running) return
        val hasGame = try {
            nativeHasGame()
        } catch (e: Throwable) {
            setStatus("No se pudo cargar libpes6play: ${e.message}")
            return
        }
        if (!hasGame) {
            setStatus(
                "Este APK no incluye el corpus AOT. Compila android.yml con " +
                    "corpus_tag=corpus para un APK jugable.",
            )
            return
        }
        running = true
        setStatus("Iniciando juego...")
        nativeStartGame(filesDir.absolutePath)
    }

    private fun showDataDialog(missing: List<String>, noElf: Boolean) {
        if (isFinishing) return
        val message = buildString {
            if (missing.isNotEmpty()) {
                append("Faltan en filesDir/assets:\n")
                append(missing.joinToString("\n"))
                append("\n\n")
            }
            if (noElf) {
                append("Falta el ELF descifrado (pes6_EBOOT.ELF).\n")
                append("Elige un EBOOT.ELF descifrado o una ISO que lo incluya.\n\n")
            }
            append("Elige la carpeta PSP_GAME/USRDIR (con los .afs) o una ISO 9660. ")
            append("La app copia/extrar solo lo necesario a su almacenamiento privado.")
        }
        val builder = AlertDialog.Builder(this)
            .setTitle("Datos de PES 6")
            .setMessage(message)
            .setCancelable(false)
            .setNegativeButton("Salir") { _, _ -> finish() }
        if (missing.isEmpty() && noElf) {
            builder.setPositiveButton("Elegir ELF") { _, _ -> pickElf() }
        } else {
            builder.setPositiveButton("Carpeta") { _, _ -> pickTree() }
            builder.setNeutralButton("ISO") { _, _ -> pickIso() }
        }
        builder.show()
    }

    private fun pickTree() {
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT_TREE).apply {
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            addFlags(Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION)
        }
        startActivityForResult(intent, REQ_TREE)
    }

    private fun pickIso() {
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            addFlags(Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION)
        }
        startActivityForResult(intent, REQ_ISO)
    }

    private fun pickElf() {
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        startActivityForResult(intent, REQ_ELF)
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (resultCode != android.app.Activity.RESULT_OK) return
        val uri = data?.data ?: return
        when (requestCode) {
            REQ_TREE -> {
                persist(uri)
                runAssetTask("Copiando carpeta...") {
                    AssetPreparer.prepareFromTree(this, uri) { message ->
                        setStatus(message)
                    }
                }
            }
            REQ_ISO -> {
                persist(uri)
                runAssetTask("Extrayendo ISO...") {
                    AssetPreparer.prepareFromIso(this, uri) { message ->
                        setStatus(message)
                    }
                }
            }
            REQ_ELF -> {
                runAssetTask("Copiando ELF...") {
                    AssetPreparer.installElf(this, uri) { message -> setStatus(message) }
                }
            }
        }
    }

    private fun persist(uri: Uri) {
        try {
            contentResolver.takePersistableUriPermission(
                uri, Intent.FLAG_GRANT_READ_URI_PERMISSION,
            )
        } catch (_: Exception) {
        }
        getSharedPreferences("pes6recomp", android.content.Context.MODE_PRIVATE).edit()
            .putString("play_last_uri", uri.toString()).apply()
    }

    private fun runAssetTask(initial: String, block: () -> AssetPreparer.Result) {
        setStatus(initial)
        worker.execute {
            val result = try {
                block()
            } catch (e: Exception) {
                AssetPreparer.Result(false, e.message ?: "error preparando datos")
            }
            runOnUiThread {
                setStatus(result.message)
                if (result.ok) {
                    startGame()
                } else {
                    showDataDialog(result.missing, !AssetPreparer.hasElf(this))
                }
            }
        }
    }

    override fun onPause() {
        try {
            nativeSetButtons(0)
        } catch (_: Throwable) {
        }
        exportLog()
        super.onPause()
    }

    override fun onDestroy() {
        handler.removeCallbacksAndMessages(null)
        worker.shutdown()
        try {
            nativeStop()
        } catch (_: Throwable) {
        }
        super.onDestroy()
    }
}
