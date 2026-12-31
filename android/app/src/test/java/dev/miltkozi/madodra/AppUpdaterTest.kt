package dev.miltkozi.madodra

import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Request
import okhttp3.Response
import okhttp3.ResponseBody.Companion.asResponseBody
import okhttp3.ResponseBody.Companion.toResponseBody
import okio.buffer
import okio.source
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.security.MessageDigest
import java.util.concurrent.CancellationException

class AppUpdaterTest {
    @get:Rule val temp = TemporaryFolder()
    private val repo = "miltkozi/madodra-translator-overlay"
    private val latest = "https://api.github.com/repos/$repo/releases/latest"
    private val releases = "https://github.com/$repo/releases"
    private val tag = "v999.2.1"
    private val prefix = "$releases/download/$tag/"
    private val apk = "MadodraOverlay-999.2.1-android.apk"
    private val cdn = "https://release-assets.githubusercontent.com/github-production-release-asset/123/xyz?sp=r&sig=x%2By%3D"
    private val data = ByteArray(200001) { it.toByte() }
    private val hash = MessageDigest.getInstance("SHA-256").digest(data).joinToString("") { "%02x".format(it) }
    private val sums = "$hash  $apk\n"

    private fun asset(name: String, size: Any = data.size, tag: String = this.tag) = JSONObject().put("name", name).put("size", size)
        .put("browser_download_url", "$releases/download/$tag/$name")
    private fun release(vararg files: JSONObject, tag: String = this.tag) = JSONObject().put("tag_name", tag)
        .put("html_url", "$releases/tag/$tag").put("draft", false).put("prerelease", false)
        .put("assets", JSONArray().apply { files.forEach { put(it) } })
    private fun valid() = release(asset(apk), asset("SHA256SUMS.txt", sums.length))
    private fun reject(block: () -> Unit) { assertThrows(UpdateError::class.java, block) }

    @Test fun semanticOrderingAndDowngradeRefusal() {
        assertTrue(compareVersions("8.9.12", "v8.10.0") < 0)
        assertTrue(compareVersions("v8.1.1", "v8.1.2") < 0)
        assertTrue(compareVersions("10.0.0", "9.99.9") > 0)
        assertEquals(0, compareVersions("v1.2.3", "1.2.3"))
        assertNull(parseRelease(valid(), "999.2.1"))
        assertNull(parseRelease(valid(), "1000.0.0"))
    }

    @Test fun versionsAreStrictUnsignedTriples() {
        for (v in listOf("", "V1.2.3", "1.2", "1.2.3.4", "01.2.3", "v1.-2.3", "1.2.3-dev",
            "v1.2.3+build", "1.2.3 ", " 1.2.3", "1.2.4294967296", "vv1.2.3")) {
            reject { compareVersions("1.0.0", v) }
            reject { compareVersions(v, "1.0.0") }
        }
    }

    @Test fun urlsRequireExactHostSchemePortAndRepository() {
        val url = prefix + apk
        assertTrue(allowedUpdateUrl(latest))
        assertTrue(allowedUpdateUrl(url))
        assertTrue(allowedUpdateUrl(url.replace("github.com", "github.com:443")))
        assertFalse(allowedUpdateUrl(latest, 1))
        assertFalse(allowedUpdateUrl("$latest?token=abc"))
        for (invalid in listOf(url.replace("https:", "http:"), url.replace(repo, "other/repo"),
            url.replace("github.com", "user@github.com"), url.replace("github.com", "github.com.evil.org"),
            url.replace("github.com", "github.com:80"), url.replace("github.com", "github.com:"),
            url.replace("github.com", "github.com\\@evil.org"), "$url#x", "$url?ref=1", "$prefix../$apk",
            "$prefix%2e%2e", "$url ", "https://github.com/", "https://api.github.com/repos/other"))
            assertFalse(invalid, allowedUpdateUrl(invalid))
    }

    @Test fun cdnOnlyOnRedirectsAndNeverWithCredentials() {
        assertFalse(allowedUpdateUrl(cdn))
        assertTrue(allowedUpdateUrl(cdn, 1))
        assertTrue(allowedUpdateUrl(cdn.replace("release-assets", "objects"), 5))
        assertFalse(allowedUpdateUrl(cdn, 6))
        for (bad in listOf(cdn.replace("https:", "http:"), cdn.replace("release-assets", "github-releases"),
            cdn.replace("123", ".."), cdn.replace("123", "%2e%2e"), "$cdn&Authorization=x", "$cdn&api_key=x",
            "$cdn&token=x", "$cdn#fragment", cdn.replace("https://", "https://u:p@")))
            assertFalse(bad, allowedUpdateUrl(bad, 1))
    }

    @Test fun releaseRequiresStableOfficialTagAndUnambiguousApk() {
        val checksum = asset("SHA256SUMS.txt", sums.length)
        assertEquals(apk, parseRelease(valid(), "1.2.3")!!.apk.name)
        assertEquals("mobile.apk", parseRelease(release(asset("mobile.apk"), checksum), "1.0.0")!!.apk.name)
        for (json in listOf(valid().put("draft", true), valid().put("prerelease", true),
            valid().put("draft", "false"), valid().put("html_url", "$releases/tag/v1.0.0"),
            release(checksum), release(asset(apk)), release(asset(apk), asset("other.apk"), checksum),
            release(asset(apk), checksum, checksum), release(asset("../bad.apk"), checksum),
            release(asset(apk).put("browser_download_url", prefix + "other.apk"), checksum),
            release(asset(apk).put("browser_download_url", cdn), checksum))) reject { parseRelease(json, "1.0.0") }
    }

    @Test fun sizesMustBePositiveBoundedIntegers() {
        for (size in listOf(0, -1, "1", 1.75, 200L * 1024 * 1024 + 1))
            reject { parseRelease(release(asset(apk, size), asset("SHA256SUMS.txt", 64)), "1.0.0") }
        reject { parseRelease(release(asset(apk), asset("SHA256SUMS.txt", 65537)), "1.0.0") }
    }

    @Test fun dualPlatformReleaseSelectsAndroidChecksum() {
        val zipName = "MadodraOverlay-v8.2.1-win64.zip"
        val apkName = "MadodraOverlay-v8.2.1-android.apk"
        val manifest = "a".repeat(64) + "  $zipName\n" + "b".repeat(64) + "  $apkName\n"
        val version = "v8.2.1"
        val json = release(asset(zipName, tag = version), asset(apkName, tag = version),
            asset("SHA256SUMS.txt", manifest.length, version), tag = version)
        val update = parseRelease(json, "8.1.0")!!
        assertEquals(apkName, update.apk.name)
        assertEquals("b".repeat(64), parseSha256Sums(manifest, update.apk.name))
    }

    @Test fun checksumFormatIsStrictAndExact() {
        assertEquals(hash, parseSha256Sums("$hash  windows.zip\r\n" + hash.uppercase() + "  $apk\r\n", apk))
        assertEquals(hash, parseSha256Sums(sums.trimEnd(), apk))
        for (bad in listOf("", sums + sums, sums.replace(apk, apk.uppercase()), sums.replace(apk, "other.apk"),
            "z" + sums.drop(1), sums.drop(1), "$hash $apk", "$hash *$apk", "$hash   $apk", "$hash  ../$apk",
            "invalid\n$sums", "$sums\n")) reject { parseSha256Sums(bad, apk) }
    }

    @Test fun stagedDownloadIsOnlyPublishedAfterVerification() {
        val dir = temp.newFolder()
        val progress = mutableListOf<Int>()
        val result = stageApk(dir, data.inputStream(), data.size.toLong(), hash, {
            assertTrue(dir.listFiles()!!.all { f -> f.extension == "part" })
            progress.add(it)
        }, {})
        assertEquals(listOf(result), dir.listFiles()!!.toList())
        assertEquals("apk", result.extension)
        assertArrayEquals(data, result.readBytes())
        assertTrue(progress.size > 1)
        assertEquals(100, progress.last())
    }

    @Test fun sizeDigestIoAndCancellationFailuresLeaveNoFiles() {
        val dir = temp.newFolder()
        val size = data.size.toLong()
        for (length in listOf(size + 1, size - 1))
            reject { stageApk(dir, data.inputStream(), length, hash, {}, {}) }
        reject { stageApk(dir, data.inputStream(), size, "0".repeat(64), {}, {}) }
        val broken = object : InputStream() {
            override fun read(): Int = throw IOException()
        }
        assertThrows(IOException::class.java) { stageApk(dir, broken, size, hash, {}, {}) }
        var cancel = false
        assertThrows(CancellationException::class.java) {
            stageApk(dir, data.inputStream(), size, hash, { cancel = true }, { if (cancel) throw CancellationException() })
        }
        assertTrue(dir.listFiles()!!.isEmpty())
    }

    // Synthetic responses at the application interceptor, before DNS or any real transport.
    private fun updater(dir: File, nowMs: () -> Long = { System.nanoTime() / 1_000_000 },
                        answer: (Request) -> Response): AppUpdater =
        AppUpdater(dir, OkHttpClient.Builder().addInterceptor { answer(it.request()) }.build(), nowMs)

    private fun Request.reply(bytes: ByteArray, redirect: String? = null) = Response.Builder()
        .request(this).protocol(Protocol.HTTP_1_1).message("fixture").code(if (redirect == null) 200 else 302)
        .body(bytes.toResponseBody()).apply {
            if (redirect != null) header("Location", redirect).header("Set-Cookie", "session=fake")
        }.build()

    @Test fun checkingDoesNotDownloadApkAndRedirectsUseFreshHeaders() {
        val dir = temp.newFolder()
        val stale = File(dir, "old.part").apply { writeText("old") }
        val urls = mutableListOf<String>()
        updater(dir) { request ->
            val url = request.url.toString()
            urls.add(url)
            assertEquals(setOf("Accept", "Accept-Encoding", "User-Agent"), request.headers.names())
            when (url) {
                latest -> request.reply(valid().toString().utf8())
                prefix + "SHA256SUMS.txt" -> request.reply(sums.utf8())
                prefix + apk -> request.reply(byteArrayOf(), cdn)
                cdn -> request.reply(data)
                else -> error("unexpected URL")
            }
        }.use {
            val update = it.check()!!
            assertEquals(listOf(latest, prefix + "SHA256SUMS.txt"), urls)
            assertTrue(stale.exists())
            val file = it.download(update) {}
            assertFalse(stale.exists())
            assertArrayEquals(data, file.readBytes())
            assertEquals(listOf(prefix + apk, cdn), urls.takeLast(2))
        }
    }

    @Test fun redirectRejectionAndFiveHopLimit() {
        for (target in listOf(latest, "http://github.com/", "https://evil.org/", cdn)) {
            var requests = 0
            updater(temp.newFolder()) { request ->
                requests++
                if (requests == 1) request.reply(valid().toString().utf8())
                else request.reply(byteArrayOf(), target)
            }.use { reject { it.check() } }
            assertEquals(if (target == cdn) 7 else 2, requests)
        }
        var calls = 0
        updater(temp.newFolder()) { calls++; it.reply(byteArrayOf(), cdn) }.use { reject { it.check() } }
        assertEquals(1, calls)
    }

    @Test fun metadataCapsAndExactSizesAreMandatory() {
        updater(temp.newFolder()) { it.reply(ByteArray(1024 * 1024 + 1)) }.use { reject { it.check() } }
        for (body in listOf(sums.dropLast(1), sums + "\n")) {
            updater(temp.newFolder()) {
                if (it.url.toString() == latest) it.reply(valid().toString().utf8()) else it.reply(body.utf8())
            }.use { reject { it.check() } }
        }
    }

    private fun Request.stream(text: String): Response {
        val body = text.utf8().inputStream().source().buffer().asResponseBody(contentLength = -1L)
        assertEquals(-1L, body.contentLength())
        return Response.Builder().request(this).protocol(Protocol.HTTP_1_1)
            .code(200).message("fixture").body(body).build()
    }

    @Test fun unknownLengthReleaseEnforcesCapAndRejectsTruncatedJson() {
        val json = valid().toString()
        val atLimit = json.padEnd(1024 * 1024)
        for (body in listOf("", json.dropLast(1), atLimit + " ")) {
            updater(temp.newFolder()) {
                assertEquals(latest, it.url.toString())
                it.stream(body)
            }.use { reject { it.check() } }
        }
        updater(temp.newFolder()) {
            it.stream(if (it.url.toString() == latest) atLimit else sums)
        }.use { assertEquals(hash, it.check()!!.sha256) }
    }

    @Test fun unknownLengthChecksumsMustMatchDeclaredSizeEvenWhenParseable() {
        for (body in listOf(sums.dropLast(1), sums.replace("\n", "\r\n"), " ".repeat(65537))) {
            updater(temp.newFolder()) {
                it.stream(if (it.url.toString() == latest) valid().toString() else body)
            }.use { reject { it.check() } }
        }
    }

    private fun downloaded(action: (AppUpdater, File) -> Unit) {
        val update = VerifiedRelease(parseRelease(valid(), "1.0.0")!!, hash)
        updater(temp.newFolder()) { it.reply(data) }.use {
            val file = it.download(update) {}
            assertTrue(file.isFile)
            action(it, file)
        }
    }

    @Test fun staleCleanupProtectsAnotherUpdatersPendingApkUntilRelease() {
        val dir = temp.newFolder()
        val update = VerifiedRelease(parseRelease(valid(), "1.0.0")!!, hash)
        updater(dir) { it.reply(data) }.use { first ->
            updater(File(dir, ".")) { it.reply(data) }.use { second ->
                val pending = first.download(update) {}
                val stale = File(dir, "old.apk").apply { writeText("old") }
                val other = second.download(update) {}
                assertFalse(stale.exists())
                assertArrayEquals(data, pending.readBytes())
                assertNotEquals(pending, other)
                first.discardPending()
                assertFalse(pending.exists())
                assertArrayEquals(data, other.readBytes())
            }
        }
    }

    @Test fun installerGraceSurvivesOwnerCloseAndExpiresOnAnotherUpdatersCleanup() {
        val dir = temp.newFolder()
        val update = VerifiedRelease(parseRelease(valid(), "1.0.0")!!, hash)
        var now = 1000L
        val clock = { now }
        val handedOff = updater(dir, clock) { it.reply(data) }.use { owner ->
            val file = owner.download(update) {}
            owner.handOff(file) { now += 180_000L } // Grace starts when launch returns.
            file
        }
        updater(File(dir, "."), clock) { it.reply(data) }.use { other ->
            other.download(update) {}
            assertArrayEquals(data, handedOff.readBytes())
            other.discardPending()
            now += 119_999L
            other.download(update) {}
            assertArrayEquals(data, handedOff.readBytes())
            other.discardPending()
            now += 2L
            other.download(update) {}
            assertFalse(handedOff.exists())
        }
    }

    @Test fun finishingOrClosingBeforeHandOffDiscardsVerifiedApk() {
        downloaded { updater, file ->
            updater.discardPending()
            assertFalse(file.exists())
            reject { updater.handOff(file) { fail("abandoned APK") } }
        }
        downloaded { updater, file ->
            updater.close()
            assertFalse(file.exists())
        }
    }

    @Test fun permissionOrInstallerFailureDiscardsApkButSuccessfulLaunchKeepsItReadable() {
        downloaded { updater, file ->
            reject { updater.handOff(file) { throw UpdateError("권한 없음") } }
            assertFalse(file.exists())
        }
        downloaded { updater, file ->
            assertThrows(SecurityException::class.java) {
                updater.handOff(file) { throw SecurityException() }
            }
            assertFalse(file.exists())
        }
        downloaded { updater, file ->
            updater.handOff(file) { assertTrue(file.isFile) }
            updater.close()
            assertArrayEquals(data, file.readBytes())
        }
    }

    @Test fun closedUpdaterCannotStartAnotherCall() {
        val instance = updater(temp.newFolder()) { error("must not connect") }
        instance.close()
        assertThrows(CancellationException::class.java) { instance.check() }
    }

    @Test fun restoredCandidateCanStillDownloadAfterMetadataRefreshFails() {
        val verified = VerifiedRelease(parseRelease(valid(), "1.0.0")!!, hash)
        val restored = VerifiedRelease.restore(verified.snapshot(), "1.0.0")
        assertEquals(verified, restored)
        updater(temp.newFolder()) { request ->
            if (request.url.toString() == latest) throw IOException("offline metadata")
            assertEquals(prefix + apk, request.url.toString())
            request.reply(data)
        }.use { client ->
            assertThrows(IOException::class.java) { client.check() }
            assertArrayEquals(data, client.download(requireNotNull(restored)) {}.readBytes())
        }
    }

    @Test fun restorationRejectsMalformedOrObsoleteMetadata() {
        val fields = VerifiedRelease(parseRelease(valid(), "1.0.0")!!, hash).snapshot()
        assertNull(VerifiedRelease.restore(fields, tag))
        assertNull(VerifiedRelease.restore(fields.drop(1).toTypedArray(), "1.0.0"))
        for ((i, bad) in listOf(0 to "other", 1 to "../bad.apk", 1 to cdn, 1 to "other.zip",
            2 to "0", 2 to "1.5", 3 to "65537", 4 to "bad")) {
            assertNull(VerifiedRelease.restore(fields.clone().also { it[i] = bad }, "1.0.0"))
        }
    }
}
