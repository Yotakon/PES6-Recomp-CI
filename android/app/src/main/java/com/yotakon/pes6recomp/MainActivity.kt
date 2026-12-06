package com.yotakon.pes6recomp

import android.app.Activity
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.os.SystemClock
import android.provider.OpenableColumns
import android.view.View
import android.widget.EditText
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity
import androidx.appcompat.app.AppCompatDelegate
import com.google.android.material.appbar.MaterialToolbar
import com.google.android.material.button.MaterialButton
import com.google.android.material.button.MaterialButtonToggleGroup
import com.google.android.material.materialswitch.MaterialSwitch
import com.google.android.material.progressindicator.LinearProgressIndicator
import com.google.android.material.tabs.TabLayout
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

class MainActivity : AppCompatActivity() {

    private lateinit var toolbar: MaterialToolbar
    private lateinit var tabs: TabLayout
    private lateinit var tabGenerate: View
    private lateinit var tabGithub: View
    private lateinit var elfLabel: TextView
    private lateinit var logView: TextView
    private lateinit var progress: LinearProgressIndicator
    private lateinit var pickElf: MaterialButton
    private lateinit var pickAfs: MaterialButton
    private lateinit var afsLabel: TextView
    private lateinit var generate: MaterialButton
    private lateinit var upload: MaterialButton
    private lateinit var saveZip: MaterialButton
    private lateinit var unitGroup: MaterialButtonToggleGroup
    private lateinit var openRelease: MaterialSwitch
    private lateinit var repoField: EditText
    private lateinit var tokenField: EditText
    private lateinit var tokenLayout: com.google.android.material.textfield.TextInputLayout
    private lateinit var validarToken: MaterialButton
    private lateinit var tokenGuardado: TextView
    private lateinit var tagField: EditText
    private lateinit var refField: EditText

    private val prefs by lazy { getSharedPreferences("pes6recomp", MODE_PRIVATE) }

    /** Evita que el watcher borre el token guardado al inicializar los campos. */
    private var cargandoCampos = true
    private val elfFile by lazy { File(filesDir, "pes6_EBOOT.ELF") }
    private val afsFile by lazy { File(filesDir, "pes6_over.afs") }
    private val overlaysDir by lazy { File(filesDir, "overlays") }
    private val generatedDir by lazy { File(filesDir, "generated") }
    private val seedsFile by lazy { File(filesDir, "pes6_semillas_auto.csv") }

    @Volatile
    private var generated = false

    /** Hay una tarea (generar/subir) en curso: no conviene recrear la UI. */
    @Volatile
    private var tareaEnCurso = false

    override fun onCreate(savedInstanceState: Bundle?) {
        val night = getSharedPreferences("pes6recomp", MODE_PRIVATE).getBoolean("night", false)
        AppCompatDelegate.setDefaultNightMode(
            if (night) AppCompatDelegate.MODE_NIGHT_YES else AppCompatDelegate.MODE_NIGHT_NO
        )
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        toolbar = findViewById(R.id.toolbar)
        tabs = findViewById(R.id.tabs)
        tabGenerate = findViewById(R.id.tabGenerate)
        tabGithub = findViewById(R.id.tabGithub)
        elfLabel = findViewById(R.id.elfLabel)
        logView = findViewById(R.id.log)
        progress = findViewById(R.id.progress)
        pickElf = findViewById(R.id.pickElf)
        pickAfs = findViewById(R.id.pickAfs)
        afsLabel = findViewById(R.id.afsLabel)
        generate = findViewById(R.id.generate)
        upload = findViewById(R.id.upload)
        saveZip = findViewById(R.id.saveZip)
        unitGroup = findViewById(R.id.unitGroup)
        openRelease = findViewById(R.id.openRelease)
        repoField = findViewById(R.id.repo)
        tokenField = findViewById(R.id.token)
        tokenLayout = findViewById(R.id.tokenLayout)
        validarToken = findViewById(R.id.validarToken)
        tokenGuardado = findViewById(R.id.tokenGuardado)
        tagField = findViewById(R.id.tag)
        refField = findViewById(R.id.ref)

        repoField.setText(prefs.getString("repo", "Yotakon/PES6-Recomp"))
        val tokenPrevio = prefs.getString("token", "").orEmpty()
        tokenField.setText("")
        tokenField.hint = if (tokenPrevio.isNotEmpty())
            "Token guardado (escribe otro para cambiarlo)" else "token de GitHub"
        tagField.setText(prefs.getString("tag", "corpus"))
        refField.setText(prefs.getString("ref", "main"))

        // Guardar cada campo en cuanto se escribe (el token sobrevive al cierre).
        persist(repoField, "repo")
        persist(tagField, "tag")
        persist(refField, "ref")
        cargandoCampos = false

        mostrarTokenGuardado(tokenPrevio.isNotEmpty())

        validarToken.setOnClickListener {
            val token = tokenField.text.toString().trim()
            val repo = repoField.text.toString().trim()
            if (token.isEmpty()) {
                message("escribe el token")
                return@setOnClickListener
            }
            if (!repo.contains('/')) {
                message("el repositorio debe ser usuario/repositorio")
                return@setOnClickListener
            }
            runTask("Validando token...") {
                try {
                    val who = GitHubClient(token, repo).checkRepo()
                    prefs.edit().putString("token", token).apply()
                    message("token válido para $who; guardado")
                    runOnUiThread {
                        tokenField.setText("")
                        mostrarTokenGuardado(true)
                    }
                } catch (e: Exception) {
                    message("token inválido: ${e.message}")
                }
            }
        }
        tokenGuardado.setOnClickListener {
            mostrarTokenGuardado(false)
            tokenField.requestFocus()
        }

        unitGroup.check(R.id.btnSpan8)
        updateThemeIcon(night)

        tabs.addOnTabSelectedListener(object : TabLayout.OnTabSelectedListener {
            override fun onTabSelected(tab: TabLayout.Tab) {
                val github = tab.position == 1
                tabGenerate.visibility = if (github) View.GONE else View.VISIBLE
                tabGithub.visibility = if (github) View.VISIBLE else View.GONE
            }

            override fun onTabUnselected(tab: TabLayout.Tab) {}
            override fun onTabReselected(tab: TabLayout.Tab) {}
        })

        toolbar.setOnMenuItemClickListener { item ->
            when (item.itemId) {
                R.id.action_theme -> {
                    if (tareaEnCurso) {
                        message("espera a que termine la tarea para cambiar el tema")
                    } else {
                        toggleTheme()
                    }
                    true
                }
                R.id.action_github -> {
                    openUrl("https://github.com/${repoField.text.toString().trim()}")
                    true
                }
                else -> false
            }
        }

        if (elfFile.isFile) {
            elfLabel.text = "ELF: ${elfFile.name} (${elfFile.length() / 1024 / 1024} MB)"
            generate.isEnabled = true
            generated = generatedDir.isDirectory && generatedDir.listFiles()?.isNotEmpty() == true
        }
        if (afsFile.isFile) {
            afsLabel.text = "Overlays: ${afsFile.name} (${afsFile.length() / 1024 / 1024} MB)"
        }
        upload.isEnabled = generated
        logView.text = CorpusZip.appDescription()

        pickElf.setOnClickListener { chooseElf() }
        pickAfs.setOnClickListener { chooseAfs() }
        generate.setOnClickListener { generateCorpus() }
        upload.setOnClickListener { uploadCorpus() }
        saveZip.setOnClickListener { guardarZip() }
    }

    private fun updateThemeIcon(night: Boolean) {
        val icon = if (night) R.drawable.ic_sun else R.drawable.ic_moon
        toolbar.menu.findItem(R.id.action_theme)?.setIcon(icon)
    }

    private fun toggleTheme() {
        val night = !prefs.getBoolean("night", false)
        prefs.edit().putBoolean("night", night).apply()
        AppCompatDelegate.setDefaultNightMode(
            if (night) AppCompatDelegate.MODE_NIGHT_YES else AppCompatDelegate.MODE_NIGHT_NO
        )
    }

    private fun openUrl(url: String) {
        try {
            startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)))
        } catch (e: Exception) {
            message("no se pudo abrir $url")
        }
    }

    private fun chooseElf() {
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
        }
        startActivityForResult(intent, REQUEST_ELF)
    }

    private fun chooseAfs() {
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
        }
        startActivityForResult(intent, REQUEST_AFS)
    }

    @Deprecated("startActivityForResult")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (resultCode != Activity.RESULT_OK) return
        val target = when (requestCode) {
            REQUEST_ELF -> elfFile
            REQUEST_AFS -> afsFile
            else -> return
        }
        val uri = data?.data ?: return
        val etiqueta = if (requestCode == REQUEST_ELF) "ELF" else "Overlays"
        runTask("Copiando $etiqueta...") {
            contentResolver.openInputStream(uri).use { input ->
                requireNotNull(input) { "no se pudo abrir el documento" }
                CorpusZip.copyToFile(this, input, target)
            }
            val name = displayName(uri)
            message("$etiqueta copiado: ${name ?: uri.lastPathSegment} -> ${target.length()} B")
            runOnUiThread {
                if (requestCode == REQUEST_ELF) {
                    elfLabel.text = "ELF: ${elfFile.name} (${elfFile.length() / 1024 / 1024} MB)"
                    generate.isEnabled = true
                } else {
                    afsLabel.text = "Overlays: ${afsFile.name} (${afsFile.length() / 1024 / 1024} MB)"
                }
            }
        }
    }

    private fun displayName(uri: Uri): String? {
        contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { cursor ->
            if (cursor.moveToFirst()) return cursor.getString(0)
        }
        return null
    }

    private fun mostrarTokenGuardado(guardado: Boolean) {
        tokenLayout.visibility = if (guardado) View.GONE else View.VISIBLE
        validarToken.visibility = if (guardado) View.GONE else View.VISIBLE
        tokenGuardado.visibility = if (guardado) View.VISIBLE else View.GONE
    }

    private fun persist(field: EditText, key: String, borrarSiVacio: Boolean = false) {
        field.addTextChangedListener(object : android.text.TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {}
            override fun afterTextChanged(s: android.text.Editable?) {
                if (cargandoCampos) return
                val text = s?.toString() ?: ""
                if (text.isEmpty() && borrarSiVacio) {
                    prefs.edit().remove(key).apply()
                } else if (text.isNotEmpty()) {
                    prefs.edit().putString(key, text).apply()
                }
            }
        })
    }

    /**
     * Semillas: primero el repo (con el token guardado), luego el asset
     * empaquetado. Asi se pueden actualizar sin recompilar el APK.
     */
    private fun ensureSeeds(ref: String): File? {
        val token = prefs.getString("token", "").orEmpty().trim()
        val repo = prefs.getString("repo", "Yotakon/PES6-Recomp").orEmpty().trim()
        val assetCount = try {
            assets.open("pes6_semillas_auto.csv").use { input ->
                input.bufferedReader().lineSequence().count { it.isNotBlank() }
            }
        } catch (e: Exception) {
            0
        }
        if (token.isNotEmpty() && repo.contains('/')) {
            try {
                val text = GitHubClient(token, repo)
                    .fileContents("profiles/pes6/analysis/pes6_semillas_auto.csv", ref)
                val count = text.lineSequence().count { it.isNotBlank() }
                if (text.isNotBlank() && (assetCount == 0 || count >= assetCount)) {
                    seedsFile.writeText(text)
                    message("semillas del repo ($ref): $count direcciones")
                    return seedsFile
                }
                if (count > 0) {
                    message("semillas del repo ($ref): $count < empaquetadas $assetCount; uso las empaquetadas")
                }
            } catch (e: Exception) {
                message("semillas del repo no disponibles (${e.message}); uso las empaquetadas")
            }
        }
        // Cache persistente: si ya se descargaron del repo, no se vuelve al
        // asset empaquetado (que puede ser mas viejo) aunque falle el token.
        if (seedsFile.isFile) {
            val cached = seedsFile.readLines().count { it.isNotBlank() }
            if (cached > 0 && cached >= assetCount) {
                message("semillas en cache: $cached direcciones")
                return seedsFile
            }
        }
        return try {
            assets.open("pes6_semillas_auto.csv").use { input ->
                seedsFile.outputStream().use { input.copyTo(it) }
            }
            val count = seedsFile.readLines().count { it.isNotBlank() }
            message("semillas empaquetadas: $count direcciones")
            seedsFile
        } catch (e: Exception) {
            message("sin semillas: ${e.message}")
            null
        }
    }

    private fun unitSpan(): Int = when (unitGroup.checkedButtonId) {
        R.id.btnSpan8 -> 0x2000
        R.id.btnSpan16 -> 0x4000
        R.id.btnSpan32 -> 0x8000
        R.id.btnSpan128 -> 0x20000
        else -> 0x2000
    }

    private fun generateCorpus() {
        val elf = elfFile
        if (!elf.isFile) {
            message("falta el ELF")
            return
        }
        generated = false
        upload.isEnabled = false
        val ref = refField.text.toString().trim().ifEmpty { "main" }
        prefs.edit().putString("ref", ref).apply()
        val handler = android.os.Handler(mainLooper)
        var visto = 0
        val poll = object : Runnable {
            override fun run() {
                val texto = try { NativeBuilder.pollLog() } catch (e: Exception) { "" }
                if (texto.length > visto) {
                    val delta = texto.substring(visto)
                    visto = texto.length
                    runOnUiThread { logView.append(delta) }
                }
                if (tareaEnCurso) handler.postDelayed(this, 1000)
            }
        }
        handler.postDelayed(poll, 1000)
        runTask("Generando corpus AOT (--auto)...") {
            CorpusZip.clearGenerated(generatedDir)
            val start = SystemClock.elapsedRealtime()
            val seeds = ensureSeeds(ref)
            val log = NativeBuilder.generateAuto(
                elf.absolutePath, generatedDir.absolutePath, unitSpan(), seeds?.absolutePath)
            val seconds = (SystemClock.elapsedRealtime() - start) / 1000
            message(log.trim())
            val files = generatedDir.listFiles()?.size ?: 0
            val size = CorpusZip.directorySize(generatedDir) / 1024 / 1024
            message("Corpus: $files ficheros, $size MB, $seconds s")
            generated = files > 0

            if (generated && afsFile.isFile) {
                message("Generando AOT de overlays (${afsFile.length() / 1024 / 1024} MB)...")
                overlaysDir.deleteRecursively()
                overlaysDir.mkdirs()
                val ok = OverlayBuilder.generate(afsFile, overlaysDir, 0x20000) { message(it) }
                val modulos = overlaysDir.listFiles()?.count { it.isDirectory } ?: 0
                message(if (ok) "overlays: $modulos modulos con AOT" else "overlays: sin AOT")
            }
            runOnUiThread {
                upload.isEnabled = generated
                saveZip.isEnabled = generated
            }
        }
    }

    private fun guardarZip() {
        if (!generated) {
            message("genera el corpus primero")
            return
        }
        runTask("Guardando corpus en Descargas...") {
            val zip = File(cacheDir, "generated.zip")
            CorpusZip.zipDirectory(generatedDir, zip)
            val nombre = "pes6_corpus_${System.currentTimeMillis()}.zip"
            if (android.os.Build.VERSION.SDK_INT >= 29) {
                val values = android.content.ContentValues().apply {
                    put(android.provider.MediaStore.Downloads.DISPLAY_NAME, nombre)
                    put(android.provider.MediaStore.Downloads.MIME_TYPE, "application/zip")
                    put(android.provider.MediaStore.Downloads.RELATIVE_PATH,
                        android.os.Environment.DIRECTORY_DOWNLOADS)
                }
                val uri = contentResolver.insert(
                    android.provider.MediaStore.Downloads.EXTERNAL_CONTENT_URI, values)
                if (uri == null) throw IllegalStateException("no se pudo crear el fichero")
                contentResolver.openOutputStream(uri)?.use { out ->
                    zip.inputStream().use { it.copyTo(out) }
                } ?: throw IllegalStateException("sin salida")
            } else {
                val dest = File(
                    android.os.Environment.getExternalStoragePublicDirectory(
                        android.os.Environment.DIRECTORY_DOWNLOADS), nombre)
                zip.copyTo(dest, overwrite = true)
            }
            message("corpus guardado en Descargas: $nombre (${zip.length() / 1024 / 1024} MB)")
        }
    }

    private fun uploadCorpus() {
        val token = tokenField.text.toString().trim()
            .ifEmpty { prefs.getString("token", "").orEmpty().trim() }
        val repo = repoField.text.toString().trim()
        val tag = tagField.text.toString().trim().ifEmpty { "corpus" }
        val ref = refField.text.toString().trim().ifEmpty { "main" }
        if (token.isEmpty()) {
            message("falta el token de GitHub")
            return
        }
        if (!repo.contains('/')) {
            message("el repositorio debe ser usuario/repositorio")
            return
        }
        prefs.edit().putString("token", token).putString("repo", repo)
            .putString("tag", tag).putString("ref", ref).apply()

        runTask("Empaquetando y subiendo el corpus...") {
            val client = GitHubClient(token, repo)
            message("GitHub: ${client.checkRepo()}")

            val zip = File(cacheDir, "generated.zip")
            val started = SystemClock.elapsedRealtime()
            val bytes = CorpusZip.zipDirectory(generatedDir, zip)
            message("zip: ${bytes / 1024 / 1024} MB (${(SystemClock.elapsedRealtime() - started) / 1000} s)")

            val release = client.ensureRelease(tag)
            message("release: ${release.htmlUrl}")
            client.deleteAsset(release.id, "generated.zip")
            client.uploadAsset(release.id, zip, "generated.zip")
            message("asset subido: generated.zip")

            if (afsFile.isFile) {
                val ovlZip = File(cacheDir, "overlays.zip")
            if (overlaysDir.isDirectory && (overlaysDir.listFiles()?.isNotEmpty() == true)) {
                val bytesOvl = CorpusZip.zipDirectory(overlaysDir, ovlZip)
                message("overlays.zip: ${bytesOvl / 1024 / 1024} MB")
                client.deleteAsset(release.id, "overlays.zip")
                client.uploadAsset(release.id, ovlZip, "overlays.zip")
                message("asset subido: overlays.zip")
            } else {
                message("AVISO: sin overlays en el telefono; CI los generara desde over.afs")
            }

            client.deleteAsset(release.id, "pes6_over.afs")
                client.uploadAsset(release.id, afsFile, "pes6_over.afs", "application/octet-stream")
                message("asset subido: pes6_over.afs")
            } else {
                message("AVISO: falta pes6_over.afs; build-corpus fallara en overlays")
            }

            client.dispatchWorkflow("build-corpus.yml", ref, mapOf("tag" to tag))
            message("workflow build-corpus.yml lanzado; sigo su estado...")
            var ultimo = ""
            var url = ""
            for (intento in 0 until 90) {
                Thread.sleep(10_000)
                val run = client.latestWorkflowRun("build-corpus.yml")
                if (run != null) {
                    if (run.first != ultimo) {
                        ultimo = run.first
                        url = run.second
                        message("build: $ultimo")
                    }
                    if (ultimo.contains("completed")) break
                }
            }
            if (url.isNotEmpty()) message("run: $url")
            zip.delete()
            if (openRelease.isChecked) {
                runOnUiThread { openUrl(release.htmlUrl) }
            }
        }
    }

    private fun runTask(initial: String, block: () -> Unit) {
        message(initial)
        setBusy(true)
        Thread {
            try {
                block()
            } catch (e: Exception) {
                message("ERROR: ${e.message ?: e.javaClass.simpleName}")
            } finally {
                runOnUiThread { setBusy(false) }
            }
        }.start()
    }

    private fun setBusy(busy: Boolean) {
        tareaEnCurso = busy
        toolbar.menu.findItem(R.id.action_theme)?.isEnabled = !busy
        progress.visibility = if (busy) View.VISIBLE else View.GONE
        if (busy) {
            window.addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        } else {
            window.clearFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        }
        pickElf.isEnabled = !busy
        pickAfs.isEnabled = !busy
        generate.isEnabled = !busy && elfFile.isFile
        upload.isEnabled = !busy && generated
    }

    private fun message(text: String) {
        if (text.isBlank()) return
        val stamp = SimpleDateFormat("HH:mm:ss", Locale.US).format(Date())
        runOnUiThread { logView.append("[$stamp] $text\n") }
    }

    companion object {
        private const val REQUEST_ELF = 1001
        private const val REQUEST_AFS = 1002
    }
}
