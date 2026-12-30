package dev.miltkozi.madodra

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
            "ADSP_LIBRARY_PATH" to "/vendor;/system;/vendor")
        var writes = 0
        repeat(2) {
            configureDspPaths("/cache", env::get) { key, value -> env[key] = value; writes++ }
        }
        assertEquals(2, writes)
        assertEquals("/cache;/dsp;/vendor", env["DSP_LIBRARY_PATH"])
        assertEquals("/cache;/vendor;/system", env["ADSP_LIBRARY_PATH"])
        env.remove("DSP_LIBRARY_PATH")
        configureDspPaths("/cache", env::get) { key, value -> env[key] = value }
        assertEquals("/cache;/vendor;/system", env["DSP_LIBRARY_PATH"])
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
        val cause = UnsatisfiedLinkError("dlopen /data/user/0/private/libQnnHtp.so error 1001\nFastRPC secret")
        assertEquals("ocr accel fallback requested=npu stage=init error=UnsatisfiedLinkError: dlopen libQnnHtp.so error 1001",
            acceleratorFallbackLog(OcrAccelerator.NPU, "init", cause))
        assertEquals("ocr accel fallback requested=gpu stage=warmup error=IllegalStateException: no_qnn_nodes",
            acceleratorFallbackLog(OcrAccelerator.GPU, "warmup", IllegalStateException("no_qnn_nodes")))
    }
}
