package dev.miltkozi.madodra

import androidx.core.content.FileProvider
import okhttp3.Call
import okhttp3.OkHttpClient
import okhttp3.Request
import org.json.JSONException
import org.json.JSONObject
import java.io.Closeable
import java.io.File
import java.io.InputStream
import java.net.Proxy
import java.net.URI
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.security.MessageDigest
import java.util.concurrent.CancellationException
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.TimeUnit

class UpdateFileProvider : FileProvider()

private const val REPO = "miltkozi/madodra-translator-overlay"
private const val LATEST = "https://api.github.com/repos/$REPO/releases/latest"
private const val RELEASES = "https://github.com/$REPO/releases"
private const val DOWNLOAD = "/$REPO/releases/download/"
private const val SUMS = "SHA256SUMS.txt"
private const val MAX_JSON = 1024L * 1024
private const val MAX_SUMS = 64L * 1024
private const val MAX_APK = 200L * 1024 * 1024
private const val MAX_HOPS = 5

internal class UpdateError(message: String) : Exception(message)
private fun verify(ok: Boolean, message: String) {
    if (!ok) throw UpdateError(message)
}

private val versionPattern = Regex("""v?(0|[1-9][0-9]{0,9})\.(0|[1-9][0-9]{0,9})\.(0|[1-9][0-9]{0,9})""")
private fun versionParts(value: String): List<UInt> {
    val match = versionPattern.matchEntire(value) ?: throw UpdateError("정식 버전 형식이 아닙니다.")
    return match.groupValues.drop(1).map { it.toUIntOrNull() ?: throw UpdateError("버전 범위를 초과했습니다.") }
}

// As with compareTo, a negative result means the current version is older.
internal fun compareVersions(current: String, remote: String): Int {
    val a = versionParts(current)
    val b = versionParts(remote)
    for (i in a.indices) if (a[i] != b[i]) return a[i].compareTo(b[i])
    return 0
}

private val namePattern = Regex("[A-Za-z0-9_+.-]{1,160}")
private fun safeName(name: String) = namePattern.matches(name) && !name.startsWith('.') &&
    !name.endsWith('.') && ".." !in name
private val cdnPath = Regex("/[A-Za-z0-9_+./-]+")
private val sensitive = setOf("token", "access_token", "password", "user", "username", "auth",
    "authorization", "api_key", "api-key", "passwd", "credentials")

internal fun allowedUpdateUrl(url: String, hop: Int = 0): Boolean {
    if (hop !in 0..MAX_HOPS || url.length > 16384 || !url.startsWith("https://") ||
        url.any { it.code !in 33..126 || it in "\\@#" }) return false
    val uri = try { URI(url) } catch (_: java.net.URISyntaxException) { return false }
    val host = uri.host ?: return false
    if (uri.rawAuthority != host && uri.rawAuthority != "$host:443") return false
    val path = uri.rawPath
    return when (host) {
        "api.github.com" -> hop == 0 && path == "/repos/$REPO/releases/latest" && uri.rawQuery == null
        "github.com" -> {
            val parts = path.removePrefix(DOWNLOAD).split('/')
            path.startsWith(DOWNLOAD) && uri.rawQuery == null && parts.size == 2 && parts.all(::safeName)
        }
        "objects.githubusercontent.com", "release-assets.githubusercontent.com" -> {
            hop > 0 && cdnPath.matches(path) && ".." !in path && "//" !in path && "/./" !in "$path/" &&
                uri.rawQuery?.split('&')?.all {
                    val key = it.substringBefore('=')
                    safeName(key) && key.lowercase() !in sensitive
                } != false
        }
        else -> false
    }
}

internal data class ReleaseAsset(val name: String, val url: String, val size: Long)
internal data class AndroidRelease(val tag: String, val apk: ReleaseAsset, val sums: ReleaseAsset)
internal data class VerifiedRelease(val release: AndroidRelease, val sha256: String) {
    // Official asset URLs are deterministic. Never persist a signed redirect URL.
    fun snapshot() = arrayOf(release.tag, release.apk.name, release.apk.size.toString(),
        release.sums.size.toString(), sha256)

    companion object {
        fun restore(snapshot: Array<String>?, current: String): VerifiedRelease? {
            if (snapshot == null || snapshot.size != 5) return null
            return runCatching {
                val (tag, name, apkSize, sumsSize, digest) = snapshot
                require(compareVersions(current, tag) < 0 && name.endsWith(".apk", ignoreCase = true))
                require(digest.matches(Regex("[0-9a-f]{64}")))
                val release = AndroidRelease(tag, releaseAsset(tag, name, apkSize.toLong()),
                    releaseAsset(tag, SUMS, sumsSize.toLong()))
                VerifiedRelease(release, digest)
            }.getOrNull()
        }
    }
}

private fun releaseAsset(tag: String, name: String, size: Long): ReleaseAsset {
    val url = "$RELEASES/download/$tag/$name"
    val limit = if (name == SUMS) MAX_SUMS else MAX_APK
    verify(safeName(name) && allowedUpdateUrl(url) && size in 1..limit,
        "배포 파일의 이름, 주소 또는 크기가 잘못되었습니다.")
    return ReleaseAsset(name, url, size)
}

internal fun parseRelease(json: JSONObject, current: String): AndroidRelease? {
    val tag = json.opt("tag_name") as? String ?: throw UpdateError("릴리스 버전이 없습니다.")
    verify(json.opt("draft") == false && json.opt("prerelease") == false &&
        json.opt("html_url") == "$RELEASES/tag/$tag", "공식 정식 릴리스가 아닙니다.")
    if (compareVersions(current, tag) >= 0) return null
    val assets = json.optJSONArray("assets") ?: throw UpdateError("배포 파일이 없습니다.")
    var apk: ReleaseAsset? = null
    var sums: ReleaseAsset? = null
    for (i in 0 until assets.length()) {
        val asset = assets.getJSONObject(i)
        val name = asset.opt("name") as? String ?: throw UpdateError("배포 파일 이름 오류")
        val checksum = name == SUMS
        if (!checksum && !name.endsWith(".apk", ignoreCase = true)) continue
        verify(if (checksum) sums == null else apk == null, "APK 또는 SHA256SUMS.txt가 중복됩니다.")
        val size = asset.opt("size")
        verify(size is Int || size is Long, "배포 파일 크기가 잘못되었습니다.")
        val item = releaseAsset(tag, name, (size as Number).toLong())
        verify(asset.opt("browser_download_url") == item.url, "배포 파일 주소가 잘못되었습니다.")
        if (checksum) sums = item else apk = item
    }
    return AndroidRelease(tag, apk ?: throw UpdateError("Android APK가 없습니다."),
        sums ?: throw UpdateError("SHA256SUMS.txt가 없습니다."))
}

private val sumPattern = Regex("([0-9A-Fa-f]{64})  ([A-Za-z0-9_+.-]{1,160})")
internal fun parseSha256Sums(text: String, filename: String): String {
    val seen = mutableSetOf<String>()
    var result: String? = null
    for (raw in text.removeSuffix("\n").splitToSequence('\n')) {
        val match = sumPattern.matchEntire(raw.removeSuffix("\r"))
            ?: throw UpdateError("SHA256SUMS.txt 형식 오류")
        val (hash, name) = match.destructured
        verify(safeName(name) && seen.add(name), "SHA-256 항목이 중복되거나 잘못되었습니다.")
        if (name == filename) result = hash.lowercase()
    }
    return result ?: throw UpdateError("APK에 맞는 SHA-256 항목이 없습니다.")
}

// Write only to the private update directory. A new random URI prevents reuse of an old read grant.
internal fun stageApk(directory: File, input: InputStream, size: Long, sha256: String,
                      progress: (Int) -> Unit, ensureActive: () -> Unit): File {
    verify(size in 1..MAX_APK && sha256.matches(Regex("[0-9a-f]{64}")), "APK 검증 정보 오류")
    val expected = sha256.chunked(2).map { it.toInt(16).toByte() }.toByteArray()
    val digest = MessageDigest.getInstance("SHA-256")
    val temp = File.createTempFile("update-", ".part", directory)
    try {
        temp.outputStream().use { out ->
            val buffer = ByteArray(64 * 1024)
            var total = 0L
            var percent = -1
            while (true) {
                ensureActive()
                val n = input.read(buffer)
                if (n < 0) break
                total += n
                verify(total <= size, "APK가 명시된 크기를 초과했습니다.")
                digest.update(buffer, 0, n)
                out.write(buffer, 0, n)
                val next = (100 * total / size).toInt()
                if (next != percent) {
                    percent = next
                    progress(next)
                }
            }
            verify(total == size, "APK 크기가 일치하지 않습니다.")
            verify(MessageDigest.isEqual(expected, digest.digest()), "APK의 SHA-256이 일치하지 않습니다.")
        }
        ensureActive()
        val apk = File(directory, temp.nameWithoutExtension + ".apk")
        Files.move(temp.toPath(), apk.toPath(), StandardCopyOption.ATOMIC_MOVE)
        return apk
    } finally {
        Files.deleteIfExists(temp.toPath())
    }
}

internal class AppUpdater(
    private val directory: File,
    client: OkHttpClient = OkHttpClient(),
    private val nowMs: () -> Long = { System.nanoTime() / 1_000_000 }
) : Closeable {
    private val http = client.newBuilder().followRedirects(false).followSslRedirects(false)
        .retryOnConnectionFailure(false).proxy(Proxy.NO_PROXY)
        .connectTimeout(8, TimeUnit.SECONDS).readTimeout(15, TimeUnit.SECONDS).build()
    @Volatile private var closed = false
    @Volatile private var active: Call? = null
    @Volatile private var pendingApk: File? = null

    @Synchronized override fun close() {
        closed = true
        active?.cancel()
        discardPending()
    }

    // close() can race the worker between the atomic rename and the UI callback.
    @Synchronized private fun track(apk: File) {
        if (closed) {
            apk.delete()
            throw CancellationException()
        }
        protectedApks[apk] = ApkProtection()
        pendingApk = apk
    }

    @Synchronized fun discardPending() {
        val apk = pendingApk ?: return
        apk.delete()
        protectedApks.remove(apk)
        pendingApk = null
    }

    @Synchronized fun handOff(apk: File, launch: () -> Unit) {
        ensureActive()
        verify(pendingApk == apk, "설치할 업데이트 파일이 없습니다.")
        try {
            launch()
            // InstallStaging opens the URI asynchronously. Change protection without
            // an unregistered gap, and detach the file from this activity's close().
            protectedApks[apk] = ApkProtection(handedOffMs = nowMs())
            pendingApk = null
        } finally {
            discardPending()
        }
    }

    private fun ensureActive() {
        if (closed || Thread.currentThread().isInterrupted) throw CancellationException()
    }

    // One worker per activity. Register before checking cancellation so close() cannot miss a new call.
    private fun <T> get(initial: String, limit: Long, exact: Long?, read: (okhttp3.ResponseBody) -> T): T {
        val metadata = initial == LATEST
        var url = initial
        val deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(if (limit == MAX_APK) 900 else 30)
        for (hop in 0..MAX_HOPS) {
            verify(allowedUpdateUrl(url, hop), "허용되지 않은 업데이트 주소입니다.")
            val request = Request.Builder().url(url)
                .header("Accept", if (metadata) "application/vnd.github+json" else "application/octet-stream")
                .header("Accept-Encoding", "identity")
                .header("User-Agent", "MadodraOverlay/" + BuildConfig.VERSION_NAME).build()
            val call = http.newCall(request)
            call.timeout().deadlineNanoTime(deadline)
            active = call
            try {
                ensureActive()
                call.execute().use { response ->
                    if (!metadata && response.code in listOf(301, 302, 303, 307, 308)) {
                        url = response.headers("Location").singleOrNull() ?: throw UpdateError("리디렉션 주소 오류")
                    } else {
                        verify(response.code == 200, "GitHub 응답 오류 · 잠시 후 다시 확인하세요.")
                        val body = response.body ?: throw UpdateError("GitHub 응답이 비어 있습니다.")
                        val length = body.contentLength()
                        verify(length == -1L || (length in 1..limit && (exact == null || length == exact)),
                            "배포 파일의 크기가 잘못되었습니다.")
                        return read(body)
                    }
                }
            } finally {
                active = null
            }
        }
        throw UpdateError("리디렉션 횟수를 초과했습니다.")
    }

    private fun text(url: String, limit: Long, exact: Long? = null) = get(url, limit, exact) { body ->
        val source = body.source()
        verify(!source.request((exact ?: limit) + 1), "업데이트 정보의 크기를 초과했습니다.")
        val bytes = source.readByteArray()
        verify(exact == null || bytes.size.toLong() == exact, "SHA256SUMS.txt 크기가 일치하지 않습니다.")
        bytes.strictText()
    }

    fun check(): VerifiedRelease? {
        val release = try {
            parseRelease(JSONObject(text(LATEST, MAX_JSON)), BuildConfig.VERSION_NAME)
        } catch (_: JSONException) {
            throw UpdateError("릴리스 정보가 누락되거나 형식이 잘못되었습니다.")
        } ?: return null
        val sums = text(release.sums.url, MAX_SUMS, release.sums.size)
        return VerifiedRelease(release, parseSha256Sums(sums, release.apk.name))
    }

    fun download(update: VerifiedRelease, progress: (Int) -> Unit): File = synchronized(downloadLock) {
        ensureActive()
        verify(pendingApk == null, "이전 업데이트 설치가 진행 중입니다.")
        val release = update.release
        val apk = release.apk
        verify(compareVersions(BuildConfig.VERSION_NAME, release.tag) < 0 &&
            apk.url == "$RELEASES/download/" + release.tag + "/" + apk.name &&
            apk.size in 1..MAX_APK, "업데이트 정보를 다시 확인하세요.")
        verify(directory.mkdirs() || directory.isDirectory, "업데이트 폴더를 만들 수 없습니다.")
        val target = directory.canonicalFile
        val now = nowMs()
        for ((file, protection) in protectedApks) {
            val handedOff = protection.handedOffMs ?: continue
            if (file.parentFile == target && now - handedOff >= INSTALL_GRACE_MS)
                protectedApks.remove(file, protection)
        }
        val stale = target.listFiles() ?: throw UpdateError("업데이트 폴더를 열 수 없습니다.")
        for (file in stale) {
            if (protectedApks.containsKey(file)) continue
            // Another owner may have discarded the file since listFiles().
            verify(file.delete() || !file.exists(), "이전 업데이트 파일을 지울 수 없습니다.")
        }
        get(apk.url, MAX_APK, apk.size) {
            stageApk(target, it.byteStream(), apk.size, update.sha256, progress, ::ensureActive).also(::track)
        }
    }

    private class ApkProtection(val handedOffMs: Long? = null)

    private companion object {
        const val INSTALL_GRACE_MS = 120_000L
        val downloadLock = Any()
        // Registration occurs under downloadLock. UI callbacks must be able to release
        // their APK without waiting for another activity's network transfer.
        val protectedApks = ConcurrentHashMap<File, ApkProtection>()
    }
}
