package dev.miltkozi.madodra

import ai.onnxruntime.OrtException
import java.io.FileNotFoundException
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class QnnDetectorTest {
    @get:Rule val temp = TemporaryFolder()

    @Test fun verifiesLengthAndDigestBeforeReplacingSkelAtomically() {
        val skel = temp.root.resolve("libQnnHtpV73Skel.so")
        val digest = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        val valid = "abc".toByteArray()
        ensureSkel(skel, 3, digest) { valid.inputStream() }
        ensureSkel(skel, 3, digest) { error("valid cache should not reopen asset") }
        for (corruption in listOf("a", "abd")) {
            skel.writeText(corruption)
            // A bad replacement must leave the previous file intact and no temp file behind.
            assertThrows(IllegalStateException::class.java) {
                ensureSkel(skel, 3, digest) { "xyz".byteInputStream() }
            }
            assertEquals(corruption, skel.readText())
            ensureSkel(skel, 3, digest) {
                assertEquals(corruption, skel.readText())
                valid.inputStream()
            }
            assertArrayEquals(valid, skel.readBytes())
            assertEquals(listOf(skel), temp.root.listFiles()?.toList())
        }
    }

    @Test fun bothFastRpcPathsPreferCacheAndRetainSearchEntriesOnce() {
        val env = mutableMapOf("DSP_LIBRARY_PATH" to "/dsp;/cache;;/dsp;/vendor",
            "ADSP_LIBRARY_PATH" to "/vendor:/system;/vendor")
        var writes = 0
        repeat(2) {
            configureDspPaths("/htp", "/cache", env::get) { key, value -> env[key] = value; writes++ }
        }
        assertEquals(2, writes)
        assertEquals("/htp;/cache;/vendor/lib/rfsa/adsp;/vendor/dsp/cdsp;/dsp;/vendor", env["DSP_LIBRARY_PATH"])
        assertEquals("/htp;/cache;/vendor/lib/rfsa/adsp;/vendor/dsp/cdsp;/vendor;/system", env["ADSP_LIBRARY_PATH"])
        env.remove("DSP_LIBRARY_PATH")
        configureDspPaths("/htp", "/cache", env::get) { key, value -> env[key] = value }
        assertEquals(env["ADSP_LIBRARY_PATH"], env["DSP_LIBRARY_PATH"])
    }

    @Test fun socVendorHasPriorityAndUnknownDevicesUseHardwareAndBoard() {
        for (vendor in listOf("Qualcomm", "Qualcomm Technologies, Inc.", "qcom", "QTI"))
            assertTrue(eligibleForQnn(vendor, "", ""))
        assertTrue(eligibleForQnn("QTI", "qcom", "kalama"))
        assertFalse(eligibleForQnn("eqtix", "qcom", "kalama"))
        for (vendor in listOf("Samsung", "Exynos", "Mediatek", "Google", "HiSilicon", "Kirin", "UNISOC"))
            assertFalse(eligibleForQnn(vendor, "qcom", "kalama"))
        assertTrue(eligibleForQnn(" ", "QCOM", ""))
        assertTrue(eligibleForQnn("UNKNOWN", "", "SM8550"))
        assertTrue(eligibleForQnn("unknown", "unknown", "kalama"))
        for (value in listOf("exynos2200", "mt6983", "tensor", "gs101", "kirin990", "unisoc")) {
            assertFalse(eligibleForQnn("unknown", value, "qcom"))
            assertFalse(eligibleForQnn("", "qcom", value))
        }
        assertFalse(eligibleForQnn("unknown", "", "unknown"))
    }

    @Test fun fallbackLogKeepsOnlyFirstLineDiagnostics() {
        val stats = OcrStats()
        assertFalse(stats.diagnostic().contains("폴백"))
        val cause = UnsatisfiedLinkError("dlopen /data/user/0/private/libQnnHtp.so error 1001\nFastRPC secret")
        assertEquals("ocr accel fallback requested=npu stage=init error=UnsatisfiedLinkError: dlopen libQnnHtp.so error 1001",
            stats.acceleratorFallbackLog(OcrAccelerator.NPU, "init", cause))
        assertEquals("init: dlopen libQnnHtp.so error 1001", stats.fallbackReason)
        assertEquals("ocr accel fallback requested=gpu stage=warmup error=IllegalStateException: no_qnn_nodes",
            stats.acceleratorFallbackLog(OcrAccelerator.GPU, "warmup", IllegalStateException("no_qnn_nodes")))
        assertTrue(stats.diagnostic().endsWith("CPU 폴백 (warmup: no_qnn_nodes)"))
    }

    @Test fun ortCodesAndProfileFailuresAreVisibleWithoutPathsOrText() {
        val stats = OcrStats()
        val cause = OrtException(OrtException.OrtErrorCode.ORT_INVALID_ARGUMENT,
            "QNN input shape output /private/user/name.txt\nEP_FAIL")
        val log = stats.acceleratorFallbackLog(OcrAccelerator.NPU, "warmup", cause)
        assertTrue(log.contains("OrtException"))
        for (token in listOf("ORT_INVALID_ARGUMENT", "QNN", "input", "output", "shape")) {
            assertTrue(log.contains(token))
            assertTrue(stats.diagnostic().contains(token))
        }
        for (hidden in listOf("private", "name.txt", "EP_FAIL")) {
            assertFalse(log.contains(hidden))
            assertFalse(stats.diagnostic().contains(hidden))
        }
        val missing = FileNotFoundException("/data/private/ocr-1234/warmup.json")
        assertTrue(stats.acceleratorFallbackLog(OcrAccelerator.GPU, "endProfiling", missing)
            .endsWith("stage=endProfiling error=FileNotFoundException"))
        assertEquals("endProfiling: FileNotFoundException", stats.fallbackReason)
    }

    @Test fun diagnosticTokensInsidePathsAreNeverReported() {
        val stats = OcrStats()
        for (path in listOf("/storage/input/code 123456/Conv.txt",
            """C:\Users\input\code 123456\Conv.txt""", """\\storage\input\code 123456\Conv.txt""")) {
            val log = stats.acceleratorFallbackLog(OcrAccelerator.GPU, "profile", FileNotFoundException(path))
            assertEquals("ocr accel fallback requested=gpu stage=profile error=FileNotFoundException", log)
            assertEquals("profile: FileNotFoundException", stats.fallbackReason)
        }
        val loader = UnsatisfiedLinkError("dlopen /data/user/0/private/libQnnHtp.so error 1001")
        val log = stats.acceleratorFallbackLog(OcrAccelerator.NPU, "init_det", loader)
        assertTrue(log.endsWith("dlopen libQnnHtp.so error 1001"))
    }

    @Test fun ioDiagnosticsNeverIncludeRelativePathWordsOrErrorCodes() {
        val stats = OcrStats()
        val path = "input code 123456 dir/Conv.txt"
        for (failure in listOf(FileNotFoundException(path), java.nio.file.NoSuchFileException(path),
            java.nio.file.AccessDeniedException(path), java.io.IOException("dlopen libQnnHtp.so error 1001"))) {
            val type = failure.javaClass.simpleName
            val log = stats.acceleratorFallbackLog(OcrAccelerator.NPU, "profile", failure)
            assertEquals("ocr accel fallback requested=npu stage=profile error=$type", log)
            assertEquals("profile: $type", stats.fallbackReason)
        }
    }

    @Test fun profilePathAcceptsSessionFilesAndReportsMissingOrEmptyProfiles() {
        val dir = temp.newFolder()
        val file = dir.resolve("warmup_123.json")
        fun rejects(path: String, reason: String) {
            assertEquals(reason, assertThrows(IllegalStateException::class.java) { warmupProfile(dir, path) }.message)
        }
        rejects("", "profile_path_empty")
        rejects("../other.json", "profile_path_invalid")
        rejects(file.name, "profile_missing")
        file.writeText("")
        rejects(file.name, "profile_empty")
        file.writeText("[]")
        assertEquals(file.canonicalFile, warmupProfile(dir, file.name))
        assertEquals(file.canonicalFile, warmupProfile(dir, file.absolutePath))
    }

    @Test fun sessionFailuresExposeOnlyKnownOpsAndProvidersAtTheCorrectStage() {
        val stats = OcrStats()
        fun log(stage: String, message: String) = stats.acceleratorFallbackLog(OcrAccelerator.NPU, stage,
            OrtException(OrtException.OrtErrorCode.ORT_NOT_IMPLEMENTED, message))
        val rec = log("init_rec", "Could not find an implementation for SkipLayerNormalization(1) " +
            "node with name 'private/MatMul'\nGelu secret")
        assertTrue(rec.contains("stage=init_rec error=OrtException: ORT_NOT_IMPLEMENTED Could implementation SkipLayerNormalization"))
        assertFalse(rec.contains("private") || rec.contains("MatMul") || rec.contains("Gelu"))
        val det = log("init_det", "Failed to find kernel for com.microsoft.NhwcFusedConv(1) " +
            "(node:'secret Conv' ep:'CPUExecutionProvider'). MLFloat16 /data/user/person/model QNN_PRIVATE\nSoftmax")
        assertTrue(det.contains("stage=init_det error=OrtException: ORT_NOT_IMPLEMENTED kernel NhwcFusedConv CPUExecutionProvider MLFloat16"))
        assertFalse(det.contains("secret") || det.contains("person") || det.contains("QNN_PRIVATE") || det.contains("Softmax"))
        assertTrue(stats.fallbackReason!!.startsWith("init_det: "))
    }
}
