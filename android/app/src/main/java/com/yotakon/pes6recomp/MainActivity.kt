package com.yotakon.pes6recomp

import android.app.Activity
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.os.SystemClock
import android.provider.OpenableColumns
import android.view.View
import android.widget.Button
import android.widget.EditText
import android.widget.ProgressBar
import android.widget.TextView
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

class MainActivity : Activity() {

    private lateinit var elfLabel: TextView
    private lateinit var logView: TextView
    private lateinit var progress: ProgressBar
    private lateinit var pickElf: Button
    private lateinit var generate: Button
    private lateinit var upload: Button
    private lateinit var repoField: EditText
    private lateinit var tokenField: EditText
    private lateinit var tagField: EditText
    private lateinit var refField: EditText

    private val prefs by lazy { getSharedPreferences("pes6recomp", MODE_PRIVATE) }
    private val elfFile by lazy { File(filesDir, "pes6_EBOOT.ELF") }
    private val generatedDir by lazy { File(filesDir, "generated") }

    @Volatile
    private var generated = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        elfLabel = findViewById(R.id.elfLabel)
        logView = findViewById(R.id.log)
        progress = findViewById(R.id.progress)
        pickElf = findViewById(R.id.pickElf)
        generate = findViewById(R.id.generate)
        upload = findViewById(R.id.upload)
        repoField = findViewById(R.id.repo)
        tokenField = findViewById(R.id.token)
        tagField = findViewById(R.id.tag)
        refField = findViewById(R.id.ref)

        repoField.setText(prefs.getString("repo", "Yotakon/PES6-Recomp"))
        tokenField.setText(prefs.getString("token", ""))
        tagField.setText(prefs.getString("tag", "corpus"))
        refField.setText(prefs.getString("ref", "main"))

        if (elfFile.isFile) {
            elfLabel.text = "ELF: ${elfFile.name} (${elfFile.length() / 1024 / 1024} MB)"
            generate.isEnabled = true
            generated = generatedDir.isDirectory && generatedDir.listFiles()?.isNotEmpty() == true
        }
        upload.isEnabled = generated
        logView.text = CorpusZip.appDescription()

        pickElf.setOnClickListener { chooseElf() }
        generate.setOnClickListener { generateCorpus() }
        upload.setOnClickListener { uploadCorpus() }
    }

    private fun chooseElf() {
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
        }
        startActivityForResult(intent, REQUEST_ELF)
    }

    @Deprecated("startActivityForResult")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode != REQUEST_ELF || resultCode != RESULT_OK) return
        val uri = data?.data ?: return
        runTask("Copiando ELF...") {
            contentResolver.openInputStream(uri).use { input ->
                requireNotNull(input) { "no se pudo abrir el documento" }
                CorpusZip.copyToFile(this, input, elfFile)
            }
            val name = displayName(uri)
            message("ELF copiado: ${name ?: uri.lastPathSegment} -> ${elfFile.length()} B")
            runOnUiThread {
                elfLabel.text = "ELF: ${elfFile.name} (${elfFile.length() / 1024 / 1024} MB)"
                generate.isEnabled = true
            }
        }
    }

    private fun displayName(uri: Uri): String? {
        contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { cursor ->
            if (cursor.moveToFirst()) return cursor.getString(0)
        }
        return null
    }

    private fun generateCorpus() {
        val elf = elfFile
        if (!elf.isFile) {
            message("falta el ELF")
            return
        }
        generated = false
        upload.isEnabled = false
        runTask("Generando corpus AOT (--auto)...") {
            CorpusZip.clearGenerated(generatedDir)
            val start = SystemClock.elapsedRealtime()
            val log = NativeBuilder.generateAuto(elf.absolutePath, generatedDir.absolutePath)
            val seconds = (SystemClock.elapsedRealtime() - start) / 1000
            message(log.trim())
            val files = generatedDir.listFiles()?.size ?: 0
            val size = CorpusZip.directorySize(generatedDir) / 1024 / 1024
            message("Corpus: $files ficheros, $size MB, $seconds s")
            generated = files > 0
            runOnUiThread { upload.isEnabled = generated }
        }
    }

    private fun uploadCorpus() {
        val token = tokenField.text.toString().trim()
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

            client.dispatchWorkflow("build-corpus.yml", ref, mapOf("tag" to tag))
            message("workflow build-corpus.yml lanzado; el APK queda en Actions > Artifacts")
            zip.delete()
            runOnUiThread {
                startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(release.htmlUrl)))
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
        progress.visibility = if (busy) View.VISIBLE else View.GONE
        if (busy) {
            window.addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        } else {
            window.clearFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        }
        pickElf.isEnabled = !busy
        generate.isEnabled = !busy && elfFile.isFile
        upload.isEnabled = !busy && generated
    }

    private fun message(text: String) {
        if (text.isBlank()) return
        val stamp = SimpleDateFormat("HH:mm:ss", Locale.US).format(Date())
        runOnUiThread {
            logView.append("[$stamp] $text\n")
        }
    }

    companion object {
        private const val REQUEST_ELF = 1001
    }
}
