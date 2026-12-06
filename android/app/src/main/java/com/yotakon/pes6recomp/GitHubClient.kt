package com.yotakon.pes6recomp

import org.json.JSONObject
import java.io.BufferedInputStream
import java.io.File
import java.io.FileInputStream
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL

/**
 * Cliente minimo de la API de GitHub (REST v3) sin dependencias externas:
 * crea la release del corpus, sube el zip como asset y lanza el workflow que
 * compila el juego en Actions.
 */
class GitHubClient(private val token: String, private val repo: String) {

    data class Release(val id: Long, val htmlUrl: String)

    private val api = "https://api.github.com"

    fun checkRepo(): String {
        val (code, body) = request("GET", "$api/repos/$repo")
        if (code != 200) fail("no se puede leer el repositorio $repo", code, body)
        return JSONObject(body).optString("full_name", repo)
    }

    /** Devuelve la release del tag, creandola si no existe. */
    fun ensureRelease(tag: String): Release {
        val (code, body) = request("GET", "$api/repos/$repo/releases/tags/$tag")
        if (code == 200) {
            val json = JSONObject(body)
            return Release(json.getLong("id"), json.optString("html_url"))
        }
        if (code != 404) fail("no se pudo consultar la release $tag", code, body)

        val payload = JSONObject()
            .put("tag_name", tag)
            .put("name", "Corpus AOT $tag")
            .put("body", "Corpus generado por PES6 Recomp Builder en el telefono.")
            .put("draft", false)
            .put("prerelease", true)
        val (createCode, createBody) = request("POST", "$api/repos/$repo/releases", payload.toString())
        if (createCode != 201) fail("no se pudo crear la release $tag", createCode, createBody)
        val json = JSONObject(createBody)
        return Release(json.getLong("id"), json.optString("html_url"))
    }

    fun deleteAsset(releaseId: Long, name: String) {
        val (code, body) = request("GET", "$api/repos/$repo/releases/$releaseId/assets")
        if (code != 200) fail("no se pudieron listar los assets de la release", code, body)
        val assets = org.json.JSONArray(body)
        for (i in 0 until assets.length()) {
            val asset = assets.getJSONObject(i)
            if (asset.optString("name") == name) {
                val id = asset.getLong("id")
                val (delCode, delBody) = request("DELETE", "$api/repos/$repo/releases/assets/$id")
                if (delCode != 204) fail("no se pudo borrar el asset $name", delCode, delBody)
            }
        }
    }

    fun uploadAsset(releaseId: Long, file: File, name: String,
                    contentType: String = "application/zip") {
        val url = URL("https://uploads.github.com/repos/$repo/releases/$releaseId/assets?name=$name")
        val connection = (url.openConnection() as HttpURLConnection).apply {
            requestMethod = "POST"
            doOutput = true
            setRequestProperty("Authorization", "Bearer $token")
            setRequestProperty("Accept", "application/vnd.github+json")
            setRequestProperty("X-GitHub-Api-Version", "2022-11-28")
            setRequestProperty("User-Agent", "PES6-Recomp-Builder")
            setRequestProperty("Content-Type", contentType)
            setFixedLengthStreamingMode(file.length())
            connectTimeout = 30_000
            readTimeout = 300_000
        }
        try {
            BufferedInputStream(FileInputStream(file)).use { input ->
                connection.outputStream.use { output -> input.copyTo(output, 64 * 1024) }
            }
            val code = connection.responseCode
            val body = readBody(connection)
            if (code != 201) fail("no se pudo subir $name", code, body)
        } finally {
            connection.disconnect()
        }
    }

    /** Lee un fichero de texto del repositorio (contents API, base64). */
    fun fileContents(path: String, ref: String? = null): String {
        val suffix = if (ref.isNullOrBlank()) "" else
            "?ref=" + java.net.URLEncoder.encode(ref, "UTF-8")
        val (code, body) = request("GET", "$api/repos/$repo/contents/$path$suffix")
        if (code != 200) fail("no se pudo leer $path", code, body)
        val content = JSONObject(body).optString("content", "")
        if (content.isEmpty()) return ""
        val raw = android.util.Base64.decode(content, android.util.Base64.DEFAULT)
        return String(raw, Charsets.UTF_8)
    }

    /** Ultimo run del workflow: (estado, url) o null si aun no aparece. */
    fun latestWorkflowRun(workflow: String): Pair<String, String>? {
        val (code, body) = request(
            "GET", "$api/repos/$repo/actions/workflows/$workflow/runs?per_page=1")
        if (code != 200) return null
        val runs = JSONObject(body).optJSONArray("workflow_runs") ?: return null
        if (runs.length() == 0) return null
        val run = runs.getJSONObject(0)
        val estado = run.optString("status", "?") +
            if (run.optString("conclusion").isNotEmpty()) "/" + run.optString("conclusion") else ""
        return estado to run.optString("html_url", "")
    }

    fun dispatchWorkflow(workflow: String, ref: String, inputs: Map<String, String>) {
        val payload = JSONObject()
            .put("ref", ref)
            .put("inputs", JSONObject(inputs))
        val (code, body) = request(
            "POST", "$api/repos/$repo/actions/workflows/$workflow/dispatches", payload.toString()
        )
        if (code != 204) fail("no se pudo lanzar el workflow $workflow", code, body)
    }

    private fun request(
        method: String, url: String, body: String? = null
    ): Pair<Int, String> {
        val connection = (URL(url).openConnection() as HttpURLConnection).apply {
            requestMethod = method
            setRequestProperty("Authorization", "Bearer $token")
            setRequestProperty("Accept", "application/vnd.github+json")
            setRequestProperty("X-GitHub-Api-Version", "2022-11-28")
            setRequestProperty("User-Agent", "PES6-Recomp-Builder")
            connectTimeout = 30_000
            readTimeout = 60_000
            if (body != null) {
                doOutput = true
                setRequestProperty("Content-Type", "application/json")
                outputStream.use { it.write(body.toByteArray()) }
            }
        }
        return try {
            val code = connection.responseCode
            code to readBody(connection)
        } finally {
            connection.disconnect()
        }
    }

    private fun readBody(connection: HttpURLConnection): String {
        val stream = try {
            if (connection.responseCode >= 400) connection.errorStream else connection.inputStream
        } catch (e: IOException) {
            return ""
        }
        return stream?.bufferedReader()?.use { it.readText() } ?: ""
    }

    private fun fail(what: String, code: Int, body: String): Nothing {
        val detail = body.take(400).replace("\n", " ")
        throw IOException("$what (HTTP $code): $detail")
    }
}
