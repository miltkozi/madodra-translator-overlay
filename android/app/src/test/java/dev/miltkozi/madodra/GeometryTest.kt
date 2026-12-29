package dev.miltkozi.madodra

import org.junit.Assert.*
import org.junit.Test

class GeometryTest {
    @Test fun scalesInsetsAndPlacement() {
        assertEquals(SafeArea(45, 5, 15, 10), SafeArea(90, 10, 30, 20).scale(2400, 1080, 1200, 540))
        assertEquals(Box(60, 30, 300, 60), Box(20, 10, 100, 20).scaled(800, 360, 2400, 1080))
    }

    @Test fun pillInsideSafeArea() {
        val safe = SafeArea(90, 30, 22, 10)
        assertEquals(90 to 30, safe.clamp(-500, -99, 100, 50, 2400, 1080))
        assertEquals(2278 to 1020, safe.clamp(3000, 3000, 100, 50, 2400, 1080))
    }

    @Test fun subtitleOutsideSpeechAndNarration() {
        val safe = SafeArea(90, 30, 22, 10)
        val area = safe.subtitle(2400, 1080)
        val usableHeight = 1080 - safe.top - safe.bottom
        assertTrue(area.bottom <= safe.top + usableHeight * 24 / 100)
        assertTrue(area.bottom < safe.top + usableHeight * 26 / 100)
        assertTrue(area.x >= 90 && area.right <= 2378 && area.y >= 30 && area.bottom < 360)
    }

    @Test fun thermalBackoff() {
        assertTrue(pollingMs(0) in 125..250)
        assertTrue(pollingMs(2) > pollingMs(1))
        assertTrue(pollingMs(3) > pollingMs(2))
    }
}
