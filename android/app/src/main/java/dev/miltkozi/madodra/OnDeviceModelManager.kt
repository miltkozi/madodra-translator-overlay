package dev.miltkozi.madodra

import android.os.StatFs
import okhttp3.Call
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.OkHttpClient
import okhttp3.Request
import java.io.File
import java.io.IOException
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.security.MessageDigest
import java.util.concurrent.CancellationException
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

internal class InsufficientModelSpace : IOException("저장 공간이 부족합니다. 모델 크기 외에 128 MB 이상을 더 확보하세요.")

internal class ModelDownload {
    private val cancelled = AtomicBoolean()
    private var call: Call? = null

    @Synchronized fun cancel() {
        cancelled.set(true)
        call?.cancel()
    }

    @Synchronized fun attach(next: Call?) {
        if (next != null) checkActive()
        call = next
    }

    fun checkActive() {
        if (cancelled.get() || Thread.currentThread().isInterrupted) throw CancellationException()
    }
}

internal data class OnDeviceModelSpec(val quant: String, val size: Long, val sha256: String) {
    init {
        require(quant.matches(Regex("[A-Z0-9_]+")) && size > 0 && sha256.matches(Regex("[0-9a-f]{64}")))
    }
    val filename = "plamo-3-translate-0.8b-$quant.gguf"
    val url = "https://huggingface.co/pfnet/plamo-3-translate-0.8b-GGUF/resolve/main/$filename"
    val sizeLabel = "${(size + 524288) / 1048576} MB"

    companion object {
        val Q4_0 = OnDeviceModelSpec("Q4_0", 547543232L,
            "33deed2822f799de4d15bb03bea1ac40efa7d663d9239ee54cc7f65f5ab92917")
        val Q4_K_M = OnDeviceModelSpec("Q4_K_M", 573126848L,
            "70891ec70dc7ab4205745a38307867c2881b99239f20327927633abfe4bc9ec6")
        val Q3_K_M = OnDeviceModelSpec("Q3_K_M", 486385856L,
            "6c64dd53a367966ec00a7335ff34bb77ad5a893b6fbc7bf9ae51f7241e0dbfbe")
        val DEFAULT = Q4_0
    }
}

internal fun allowedModelUrl(url: HttpUrl): Boolean {
    if (!url.isHttps || url.port != 443 || url.username.isNotEmpty() || url.password.isNotEmpty()) return false
    val host = url.host
    return host in setOf("huggingface.co", "cas-bridge.xethub.hf.co", "us.aws.cdn.hf.co",
        "cdn-lfs.hf.co", "cdn-lfs-us-1.hf.co", "cdn-lfs-eu-1.hf.co") ||
        (host.endsWith(".huggingface.co") && host.split('.').all { it.isNotEmpty() })
}

internal class OnDeviceModelManager(
    filesDir: File,
    val spec: OnDeviceModelSpec = OnDeviceModelSpec.DEFAULT,
    private val client: OkHttpClient = defaultClient,
    private val availableBytes: (File) -> Long = { StatFs(it.absolutePath).availableBytes }
) {
    private val dir = File(filesDir, "models")
    private val part = File(dir, spec.filename + ".part")
    fun modelFile() = File(dir, spec.filename)

    // Cheap status for UI only. The inference worker validates the bytes before use.
    fun isModelReady() = modelFile().let { it.isFile && it.length() == spec.size }

    private data class Verified(val path: String, val size: Long, val modified: Long, val hash: String)

    @androidx.annotation.WorkerThread
    fun verifyInstalled(checkActive: () -> Unit = {}): Boolean = synchronized(lock) {
        val file = modelFile()
        fun stamp() = Verified(file.absolutePath, file.length(), file.lastModified(), spec.sha256)
        if (!file.isFile) return@synchronized false
        val before = stamp()
        if (verified == before) return@synchronized true
        val hash = MessageDigest.getInstance("SHA-256")
        if (before.size == spec.size) file.inputStream().use { input ->
            val buffer = ByteArray(256 * 1024)
            while (true) {
                checkActive()
                val n = input.read(buffer)
                if (n < 0) break
                hash.update(buffer, 0, n)
            }
        }
        checkActive()
        if (before != stamp()) return@synchronized false
        if (before.size != spec.size || hash.digest().joinToString("") { "%02x".format(it) } != spec.sha256) {
            verified = null
            Files.deleteIfExists(file.toPath())
            return@synchronized false
        }
        verified = before
        true
    }

    fun deleteModel() = synchronized(lock) {
        check(active == null)
        verified = null
        Files.deleteIfExists(part.toPath())
        Files.deleteIfExists(modelFile().toPath())
    }

    fun download(transfer: ModelDownload = ModelDownload(),
                 progress: (bytesDone: Long, bytesTotal: Long, speedBps: Long) -> Unit) {
        require(!client.followRedirects)
        synchronized(lock) {
            check(active == null)
            active = transfer
        }
        try {
            check(dir.isDirectory || dir.mkdirs())
            Files.deleteIfExists(part.toPath())
            transfer.checkActive()
            if (availableBytes(dir) < spec.size + 128L * 1024 * 1024) throw InsufficientModelSpace()
            var url = spec.url.toHttpUrl()
            for (redirect in 0..5) {
                require(allowedModelUrl(url))
                val request = Request.Builder().url(url).header("Accept-Encoding", "identity").build()
                val next = client.newCall(request)
                transfer.attach(next)
                next.execute().use { response ->
                    if (response.isRedirect) {
                        check(redirect < 5)
                        url = requireNotNull(url.resolve(requireNotNull(response.header("Location"))))
                    } else {
                        check(response.code == 200)
                        val body = checkNotNull(response.body)
                        val length = body.contentLength()
                        check(length == -1L || length == spec.size)
                        val hash = MessageDigest.getInstance("SHA-256")
                        val buffer = ByteArray(65536)
                        var done = 0L
                        val start = System.nanoTime()
                        var last = start
                        val input = body.byteStream()
                        part.outputStream().use { output ->
                            while (true) {
                                transfer.checkActive()
                                val n = input.read(buffer)
                                if (n < 0) break
                                done += n
                                check(done <= spec.size)
                                hash.update(buffer, 0, n)
                                output.write(buffer, 0, n)
                                val now = System.nanoTime()
                                if (now - last >= 200_000_000 || done == spec.size) {
                                    progress(done, spec.size, done * 1_000_000_000 / (now - start).coerceAtLeast(1))
                                    last = now
                                }
                            }
                            check(done == spec.size && hash.digest().joinToString("") { "%02x".format(it) } == spec.sha256)
                            output.fd.sync()
                        }
                        synchronized(lock) { synchronized(transfer) {
                            transfer.checkActive()
                            Files.move(part.toPath(), modelFile().toPath(),
                                StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
                            verified = null
                        } }
                        return
                    }
                }
            }
        } catch (e: IOException) {
            transfer.checkActive()
            throw e
        } finally {
            synchronized(lock) {
                part.delete()
                transfer.attach(null)
                active = null
            }
        }
    }

    companion object {
        private val lock = Any()
        private var active: ModelDownload? = null
        private var verified: Verified? = null
        private val defaultClient by lazy {
            OkHttpClient.Builder().followRedirects(false).followSslRedirects(false)
                .readTimeout(60, TimeUnit.SECONDS).build()
        }
    }
}
