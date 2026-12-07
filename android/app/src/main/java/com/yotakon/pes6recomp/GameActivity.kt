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
 * Unica activity de la app: elige una ISO/carpeta, copia los datos al
 * almacenamiento privado y arranca el host nativo (libpes6play.so).
 *
 * SDLActivity crea la ventana; SDL_main abre la superficie Vulkan. Esta clase
 * solo escribe en Descargas el log (PES6Recomp_log.txt).
 */
class GameActivity : SDLActivity() {

    companion object {
        private const val REQ_TREE = 5101
        private const val REQ_ISO = 5102
        private const val REQ_ALLFILES = 5103
        private const val REQ_PERM = 5104

        init {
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
    private var dialog: AlertDialog? = null
    private var started = false
    private var preparing = false
    private var afterPermission: (() -> Unit)? = null

    override fun getLibraries(): Array<String> = arrayOf("SDL3", "pes6play")

    override fun getMainFunction(): String = "SDL_main"

    private val logExporter = LogExporter(this) {
        try {
            nativeStatus()
        } catch (_: Throwable) {
            ""
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        installCrashLogging()
        setupOverlay()
        handler.post(pollStatus)
        handler.postDelayed({ prepareOrStart() }, 500)
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (!hasFocus) return
        window.decorView.systemUiVisibility = (
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
                View.SYSTEM_UI_FLAG_FULLSCREEN or
                View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
                View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN or
                View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION or
                View.SYSTEM_UI_FLAG_LAYOUT_STABLE
            )
    }

    private fun setupOverlay() {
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
            setBackgroundColor(0xAA000000.toInt())
            textSize = 15f
            setPadding(28, 14, 28, 14)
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
        params.topMargin = 24
        content.addView(status, params)
        statusView = status
    }

    private fun installCrashLogging() {
        logExporter.rotate()
        logExporter.note("onCreate")
        logExporter.start()
        val previous = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { thread, error ->
            logExporter.note("EXCEPCION no capturada en ${thread.name}: ${android.util.Log.getStackTraceString(error)}")
            logExporter.flush()
            previous?.uncaughtException(thread, error)
        }
    }

    private fun setStatus(text: String) {
        logExporter.note("estado: $text")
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
                // "Ejecutando..." desaparece para dejar ver el juego; los
                // errores y paradas se quedan visibles.
                statusView?.visibility =
                    if (text.startsWith("Ejecutando")) View.GONE else View.VISIBLE
            }
            handler.postDelayed(this, 500)
        }
    }

    private fun prepareOrStart() {
        if (isFinishing || isDestroyed) return
        worker.execute {
            val ready = AssetPreparer.hasAssets(this)
            runOnUiThread {
                if (ready) {
                    startGame()
                } else {
                    showDataDialog(
                        "Elige la ISO de PES 6 (PSP) o la carpeta PSP_GAME/USRDIR. " +
                            "Se creara la carpeta PES6Recomp en la raiz del almacenamiento (datos y logs).",
                    )
                }
            }
        }
    }

    private fun startGame() {
        if (started) return
        dialog?.dismiss()
        dialog = null
        val hasGame = try {
            nativeHasGame()
        } catch (e: Throwable) {
            setStatus("No se pudo cargar el host nativo: ${e.message}")
            return
        }
        if (!hasGame) {
            setStatus("Este APK no incluye el motor del juego (build sin corpus).")
            return
        }
        started = true
        setStatus("Iniciando juego...")
        logExporter.note("nativeStartGame")
        nativeStartGame(Storage.root(this).absolutePath)
    }

    private fun showDataDialog(message: String) {
        if (isFinishing || isDestroyed) return
        dialog?.dismiss()
        dialog = AlertDialog.Builder(this, android.R.style.Theme_Material_Dialog_Alert)
            .setTitle("Datos de PES 6")
            .setMessage(message)
            .setCancelable(false)
            .setPositiveButton("ISO") { _, _ -> pickIso() }
            .setNeutralButton("Carpeta") { _, _ -> pickTree() }
            .setNegativeButton("Salir") { _, _ -> finish() }
            .show()
        // Con el tema oscuro de la app los botones salian en negro sobre gris
        // y no se veian: se fuerza un color claro y un area tactil amplia.
        dialog?.let { d ->
            for (which in intArrayOf(
                AlertDialog.BUTTON_POSITIVE, AlertDialog.BUTTON_NEUTRAL, AlertDialog.BUTTON_NEGATIVE,
            )) {
                d.getButton(which)?.apply {
                    setTextColor(0xFF80CBC4.toInt())
                    textSize = 18f
                    minHeight = 140
                }
            }
        }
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

    /** Pide acceso a todos los archivos (carpeta PES6Recomp en la raiz) y continua. */
    private fun requireStorage(next: () -> Unit) {
        if (Storage.hasAllFiles(this)) {
            next()
            return
        }
        afterPermission = next
        setStatus("Concede el acceso a archivos para crear la carpeta PES6Recomp")
        if (android.os.Build.VERSION.SDK_INT >= 30) {
            try {
                startActivityForResult(
                    Intent(
                        android.provider.Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                        Uri.parse("package:$packageName"),
                    ),
                    REQ_ALLFILES,
                )
            } catch (_: Exception) {
                startActivityForResult(
                    Intent(android.provider.Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION),
                    REQ_ALLFILES,
                )
            }
        } else {
            requestPermissions(
                arrayOf(android.Manifest.permission.WRITE_EXTERNAL_STORAGE), REQ_PERM,
            )
        }
    }

    private fun permissionDone() {
        val next = afterPermission ?: return
        afterPermission = null
        if (!Storage.hasAllFiles(this)) {
            logExporter.note("sin permiso de archivos: se usa almacenamiento privado")
        }
        next()
    }

    override fun onRequestPermissionsResult(
        requestCode: Int, permissions: Array<out String>, grantResults: IntArray,
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQ_PERM) permissionDone()
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == REQ_ALLFILES) {
            permissionDone()
            return
        }
        if (resultCode != RESULT_OK) {
            if (!started && dialog?.isShowing != true) prepareOrStart()
            return
        }
        val uri = data?.data ?: return
        when (requestCode) {
            REQ_TREE -> {
                persist(uri)
                requireStorage {
                    runPrepare("Copiando carpeta...") {
                        AssetPreparer.prepareFromTree(this, uri) { message -> setStatus(message) }
                    }
                }
            }
            REQ_ISO -> {
                persist(uri)
                requireStorage {
                    runPrepare("Extrayendo ISO...") {
                        AssetPreparer.prepareFromIso(this, uri) { message -> setStatus(message) }
                    }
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
        getSharedPreferences("pes6recomp", MODE_PRIVATE).edit()
            .putString("last_uri", uri.toString()).apply()
    }

    private fun runPrepare(initial: String, block: () -> AssetPreparer.Result) {
        if (preparing) return
        preparing = true
        setStatus(initial)
        worker.execute {
            val result = try {
                block()
            } catch (e: Throwable) {
                logExporter.note("ERROR preparando datos: ${android.util.Log.getStackTraceString(e)}")
                AssetPreparer.Result(false, e.message ?: e.javaClass.simpleName)
            }
            runOnUiThread {
                preparing = false
                setStatus(result.message)
                if (result.ok) {
                    startGame()
                } else {
                    showDataDialog(
                        result.message +
                            "\n\nVuelve a elegir la ISO o la carpeta PSP_GAME/USRDIR.",
                    )
                }
            }
        }
    }

    override fun onPause() {
        try {
            nativeSetButtons(0)
        } catch (_: Throwable) {
        }
        worker.execute { logExporter.flush() }
        super.onPause()
    }

    override fun onDestroy() {
        handler.removeCallbacksAndMessages(null)
        worker.shutdown()
        try {
            nativeStop()
        } catch (_: Throwable) {
        }
        logExporter.stop()
        super.onDestroy()
    }
}
