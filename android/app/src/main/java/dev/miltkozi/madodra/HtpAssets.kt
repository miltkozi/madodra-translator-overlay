package dev.miltkozi.madodra

import android.content.Context
import android.system.Os
import java.io.File
import java.io.InputStream

internal fun configureDspPaths(htp: String, qnn: String, get: (String) -> String?, set: (String, String) -> Unit) {
    val prefix = listOf(htp, qnn, "/vendor/lib/rfsa/adsp", "/vendor/dsp/cdsp")
    val dsp = get("DSP_LIBRARY_PATH")
    val adsp = get("ADSP_LIBRARY_PATH")
    fun merge(key: String, old: String?, fallback: String?) {
        val previous = old?.takeIf(String::isNotBlank) ?: fallback.orEmpty()
        val paths = previous.split(';', ':').map(String::trim).filter(String::isNotEmpty)
        val value = (prefix + paths).distinct().joinToString(";")
        if (value != old) set(key, value)
    }
    merge("DSP_LIBRARY_PATH", dsp, adsp ?: "/system/lib/rfsa/adsp;/dsp")
    merge("ADSP_LIBRARY_PATH", adsp, dsp)
}

internal object HtpAssets {
    @Synchronized fun configurePaths(context: Context) {
        configureDspPaths(File(context.filesDir, "htp").absolutePath, File(context.filesDir, "qnn").absolutePath,
            Os::getenv) { key, value -> Os.setenv(key, value, true) }
    }

    @Synchronized fun prepare(context: Context) {
        configurePaths(context)
        extract(File(context.filesDir, "htp")) { name -> context.assets.open("htp/$name") }
    }

    fun extract(dir: File, open: (String) -> InputStream) {
        val pending = listOf(73, 75, 79, 81).map { "libggml-htp-v$it.so" }.toMutableSet()
        val rows = open("manifest.txt").bufferedReader().use { it.readLines() }
        val entry = Regex("""([^ ]+) ([1-9][0-9]*) ([0-9a-f]{64})""")
        val files = rows.map {
            val (name, length, digest) = checkNotNull(entry.matchEntire(it)).destructured
            check(pending.remove(name))
            Triple(name, length.toLong(), digest)
        }
        check(pending.isEmpty())
        check(dir.isDirectory || dir.mkdirs())
        for ((name, length, digest) in files) {
            ensureSkel(File(dir, name), length, digest) { open(name) }
        }
    }
}
