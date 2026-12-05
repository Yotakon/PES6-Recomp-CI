package com.yotakon.pes6recomp

/** Puente con el generador AOT nativo (psp_recomp --auto). */
object NativeBuilder {
    init {
        System.loadLibrary("pes6recomp")
    }

    /**
     * Genera el corpus AOT en [outputDir] a partir del ELF descifrado.
     * Devuelve el log del generador (incluye el informe JSON al final).
     */
    external fun generateAuto(elfPath: String, outputDir: String, unitSpan: Int = 0x2000,
                             seedsPath: String? = null): String

    /** Ultimo log acumulado del generador (para mostrar progreso en vivo). */
    external fun pollLog(): String
}
