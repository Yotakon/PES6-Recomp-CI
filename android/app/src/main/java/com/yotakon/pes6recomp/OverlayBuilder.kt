package com.yotakon.pes6recomp

import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * Genera el AOT de los overlays en el propio telefono, a partir de `over.afs`.
 *
 * Puerto de `tools/extraer_overlays.py --generar-aot`:
 *  1. parsea los modulos MWo3 (cabecera de 0x40 B, paginas de 0x8000),
 *  2. construye un ELF sintetico por modulo (.text en su direccion de carga),
 *  3. genera con `psprecomp --auto` (JNI),
 *  4. renombra los simbolos por modulo y quita el registro denso,
 *  5. escribe `registro_overlays.{hpp,cpp,json}`.
 */
object OverlayBuilder {

    private const val PAGE = 0x8000
    private const val CABECERA = 0x40
    private const val HUECO_DATOS = 0x40
    private const val RAM_LO = 0x08800000L
    private const val RAM_HI = 0x0A000000L

    data class Modulo(
        val id: Int,
        val name: String,
        val slug: String,
        val offset: Long,
        val load: Long,
        val text: Long,
        val data: Long
    )

    /** Devuelve true si genero al menos un modulo. */
    fun generate(afs: File, destino: File, span: Int = 0x20000, log: (String) -> Unit): Boolean {
        if (!afs.isFile) {
            log("overlays: falta ${afs.name}")
            return false
        }
        val bytes = afs.readBytes()
        val modulos = parsear(bytes).filter { it.text > CABECERA }
        if (modulos.isEmpty()) {
            log("overlays: no se encontro ningun MWo3")
            return false
        }
        log("overlays: ${modulos.size} modulos con codigo")

        destino.mkdirs()
        val generados = mutableListOf<String>()
        for (m in modulos) {
            val salida = File(destino, m.slug)
            salida.deleteRecursively()
            salida.mkdirs()
            val elf = File(destino, "${m.slug}.elf")
            elf.writeBytes(construirElf(bytes, m))
            val inicio = System.currentTimeMillis()
            val out = NativeBuilder.generateAuto(elf.absolutePath, salida.absolutePath, span, null)
            val unidades = salida.listFiles()?.count { it.name.startsWith("generated_unit_") } ?: 0
            if (unidades == 0) {
                log("overlays: ${m.name} sin unidades; ${out.takeLast(200)}")
                salida.deleteRecursively()
                continue
            }
            renombrar(salida, m.slug)
            File(salida, "overlay.json").writeText(
                "{\"overlay\":\"${m.name}\",\"slug\":\"${m.slug}\",\"load\":${m.load}," +
                    "\"unidades\":$unidades}")
            generados.add(m.slug)
            log("overlays: ${m.name} -> $unidades unidades (${(System.currentTimeMillis() - inicio) / 1000} s)")
        }
        if (generados.isEmpty()) return false
        escribirRegistro(destino, generados.sorted())
        return true
    }

    fun parsear(d: ByteArray): List<Modulo> {
        val out = mutableListOf<Modulo>()
        val ids = mutableSetOf<Int>()
        var off = 0
        while (off + CABECERA < d.size) {
            if (d[off] != 'M'.code.toByte() || d[off + 1] != 'W'.code.toByte() ||
                d[off + 2] != 'o'.code.toByte() || d[off + 3] != '3'.code.toByte()
            ) {
                off += PAGE
                continue
            }
            val bb = ByteBuffer.wrap(d, off, 0x40).order(ByteOrder.LITTLE_ENDIAN)
            val id = bb.getInt(4)
            val load = bb.getInt(8).toLong() and 0xFFFFFFFFL
            val text = bb.getInt(12).toLong() and 0xFFFFFFFFL
            val data = bb.getInt(16).toLong() and 0xFFFFFFFFL
            val nombre = String(d, off + 0x20, 0x40).substringBefore('\u0000')
            val valido = id in 1..0x40 && load in RAM_LO until RAM_HI &&
                nombre.endsWith(".ovl") && text > 0 &&
                off + CABECERA + text + data <= d.size && id !in ids
            if (valido) {
                ids.add(id)
                out.add(Modulo(id, nombre, slug(nombre), off.toLong(), load, text, data))
            }
            off += PAGE
        }
        return out.sortedBy { it.id }
    }

    private fun slug(nombre: String): String =
        nombre.removeSuffix(".ovl").lowercase().replace('-', '_')

    /** ELF32 MIPS LE con .text en load y .data en load+text+0x40. */
    private fun construirElf(d: ByteArray, m: Modulo): ByteArray {
        val base = (m.offset + CABECERA).toInt()
        val text = d.copyOfRange(base, base + m.text.toInt())
        val dataAddr = m.load + HUECO_DATOS + m.text
        val data = d.copyOfRange(base + m.text.toInt(), base + (m.text + m.data).toInt())
        var entry = m.load
        if (text.size >= 4) {
            val w = ByteBuffer.wrap(text, 0, 4).order(ByteOrder.LITTLE_ENDIAN).int.toLong() and 0xFFFFFFFFL
            if (w == 0L || (w in RAM_LO until RAM_HI)) entry = 0
        }

        val offText = 0x100
        val offData = offText + text.size
        val shstr = "\u0000.text\u0000.data\u0000.shstrtab\u0000".toByteArray(Charsets.ISO_8859_1)
        val offShstr = (offData + data.size + 15) and 15.inv()
        val shoff = (offShstr + shstr.size + 15) and 15.inv()
        val fin = shoff + 4 * 40

        val out = ByteBuffer.allocate(fin).order(ByteOrder.LITTLE_ENDIAN)
        // ELF header
        out.put(byteArrayOf(0x7F, 'E'.code.toByte(), 'L'.code.toByte(), 'F'.code.toByte(), 1, 1, 1))
        out.put(ByteArray(9))
        out.putShort(2); out.putShort(8); out.putInt(1)          // ET_EXEC, MIPS
        out.putInt(entry.toInt()); out.putInt(52); out.putInt(shoff)
        out.putInt(0x10A23001)
        out.putShort(52); out.putShort(32); out.putShort(2)      // phnum
        out.putShort(40); out.putShort(4); out.putShort(3)       // shnum, shstrndx
        // Program headers
        out.putInt(1); out.putInt(offText); out.putInt(m.load.toInt()); out.putInt(m.load.toInt())
        out.putInt(text.size); out.putInt(text.size); out.putInt(5); out.putInt(0x1000)
        out.putInt(1); out.putInt(offData); out.putInt(dataAddr.toInt()); out.putInt(dataAddr.toInt())
        out.putInt(data.size); out.putInt(data.size); out.putInt(6); out.putInt(0x1000)
        while (out.position() < offText) out.put(0)
        out.put(text); out.put(data)
        while (out.position() < offShstr) out.put(0)
        out.put(shstr)
        while (out.position() < shoff) out.put(0)
        fun sh(name: Int, type: Int, flags: Int, addr: Long, off: Int, size: Int, align: Int) {
            out.putInt(name); out.putInt(type); out.putInt(flags); out.putInt(addr.toInt())
            out.putInt(off); out.putInt(size); out.putInt(0); out.putInt(0)
            out.putInt(align); out.putInt(0)
        }
        sh(0, 0, 0, 0, 0, 0, 0)
        sh(1, 1, 6, m.load, offText, text.size, 0x1000)
        sh(7, 1, 3, dataAddr, offData, data.size, 0x1000)
        sh(19, 3, 0, 0, offShstr, shstr.size, 1)
        return out.array()
    }

    private fun renombrar(dir: File, slug: String) {
        val patrones = listOf(
            Regex("recomp_unit_(\\d+)") to { s: String -> "recomp_unit_ovl_${slug}_$s" },
            Regex("register_generated_unit_(\\d+)") to { s: String -> "ovl_${slug}_reg_$s" },
            Regex("register_generated_functions") to { _: String -> "ovl_${slug}_register" }
        )
        dir.listFiles()?.filter { it.extension == "cpp" || it.extension == "hpp" }?.forEach { f ->
            var t = f.readText()
            t = repararEntry(t)
            for ((re, rep) in patrones) {
                t = re.replace(t) { m -> rep(m.groupValues.getOrElse(1) { "" }) }
            }
            t = Regex("^[ \\t]*runtime\\.register_generated_unit\\([^\\n]*\\n", RegexOption.MULTILINE)
                .replace(t, "")
            f.writeText(t)
        }
    }

    /** Declara local_pc/entry_id si el generador los usa sin declararlos. */
    private fun repararEntry(texto: String): String {
        if (!texto.contains("(void)direct_entry_id;")) return texto
        val m = Regex("void\\s+\\w+_entry\\s*\\([^)]*\\)\\s*\\{").find(texto) ?: return texto
        val ini = m.range.last + 1
        val ld = texto.indexOf("LOCAL_DISPATCH:", ini)
        if (ld < 0) return texto
        if (texto.substring(ini, ld).contains("std::uint32_t local_pc")) return texto
        return Regex("^([ \\t]*)\\(void\\)direct_entry_id;[ \\t]*\\n", RegexOption.MULTILINE)
            .replaceFirst(
                texto,
                "$1(void)direct_entry_id;\n$1std::uint32_t local_pc = ctx.pc;\n" +
                    "$1std::uint32_t entry_id = direct_entry_id;\n"
            )
    }

    private fun escribirRegistro(destino: File, slugs: List<String>) {
        val hpp = StringBuilder()
        hpp.append("#pragma once\n\nnamespace psprecomp {\nclass Runtime;\n\n")
        slugs.forEach { hpp.append("void ovl_${it}_register(Runtime &);\n") }
        hpp.append("\nbool registrar_overlay_aot(Runtime &, const char *nombre);\n")
        hpp.append("} // namespace psprecomp\n")
        File(destino, "registro_overlays.hpp").writeText(hpp.toString())

        val cpp = StringBuilder()
        cpp.append("#include \"registro_overlays.hpp\"\n")
        cpp.append("#include \"psprecomp/runtime.hpp\"\n#include <cstring>\n\n")
        cpp.append("namespace psprecomp {\n")
        cpp.append("bool registrar_overlay_aot(Runtime &rt, const char *nombre) {\n")
        cpp.append("    if (nombre == nullptr) return false;\n")
        slugs.forEach {
            cpp.append("    if (std::strcmp(nombre, \"$it\") == 0) { ovl_${it}_register(rt); return true; }\n")
        }
        cpp.append("    return false;\n}\n} // namespace psprecomp\n")
        File(destino, "registro_overlays.cpp").writeText(cpp.toString())

        File(destino, "registro_overlays.json").writeText(
            "{\"overlays\":[" + slugs.joinToString(",") { "\"$it\"" } + "]}")
    }
}
