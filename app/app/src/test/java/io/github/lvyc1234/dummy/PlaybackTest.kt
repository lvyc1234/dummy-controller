package io.github.lvyc1234.dummy

import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test

class PlaybackTest {
    @Test fun compatibleProgramTiming() {
        val p = Program("间隔测试", listOf(
            Point(Robot.home, 10),
            Point(Robot.home.axis(0, 0.8), 10, waitMs = 0, travelMs = 176),
            Point(Robot.home.axis(0, 1.6), 10, waitMs = 300, travelMs = 207)
        ))
        val json = JSONObject(p.json().toString())
        assertEquals(p, Program.parse(json))
        val row = json.getJSONArray("steps").getJSONObject(1)
        row.remove("travelMs")
        val old = Program.parse(json)
        assertEquals(Point(Robot.home.axis(0, 0.8), 10, 0), old.steps[1])
        for (invalid in listOf(-1, 600001, 15.5, "145", JSONObject.NULL)) {
            row.put("travelMs", invalid)
            assertTrue(runCatching { Program.parse(json) }.isFailure)
        }
    }

    @Test fun durationMatchesRef() {
        val origin = Robot.home
        assertEquals(0L, Playback.durationMs(origin, origin, 10))
        assertEquals(7500L, Playback.durationMs(origin, Robot.rest, 10))
        assertEquals(84L, Playback.durationMs(origin, origin.axis(0, 1.0), 10))
        assertEquals(1000L, Playback.durationMs(origin, origin.axis(5, 7.2), 10))
        // J4 travels farther than J6, and on a tie J4 is still the reference.
        val j4 = origin.axis(3, 15.0)
        assertEquals(1000L, Playback.durationMs(origin, j4.axis(5, 14.0), 10))
        assertEquals(1000L, Playback.durationMs(origin, j4.axis(5, -15.0), 10))
        assertEquals(2223L, Playback.durationMs(origin, j4.axis(5, 16.0), 10))
        assertEquals(167L, Playback.durationMs(Robot.rest.axis(1, -75.0), Robot.rest, 10))
        assertTrue(runCatching { Playback.durationMs(origin, origin, 0) }.isFailure)
        assertTrue(runCatching { Playback.durationMs(origin.axis(2, Double.NaN), origin, 10) }.isFailure)
    }

    @Test fun recordingAndCommandTimeAreIndependentOfDwell() {
        val dest = Point(Robot.home.axis(0, 1.2), 10, waitMs = 700)
        assertEquals(100L, Playback.transitionMs(Robot.home, dest))
        assertEquals(160L, Playback.transitionMs(Robot.home, dest.copy(travelMs = 160)))
        assertEquals(200L, Playback.transitionMs(Robot.home, dest.copy(speed = 5, travelMs = 160)))
        assertEquals(0L, Playback.transitionMs(dest.q, dest))
        assertTrue(runCatching { dest.copy(travelMs = -1) }.isFailure)
        assertTrue(runCatching { dest.copy(travelMs = 600001) }.isFailure)
    }

    @Test fun straightBlendingNeedsBoundedLeadAndLatency() {
        val origin = Robot.home
        val point = origin.axis(0, 0.4)
        val next = origin.axis(0, 1.0)
        assertTrue(Playback.canBlend(origin, point, next, 10, 40))
        assertTrue(Playback.canBlend(point, point, next, 10, 40))
        assertFalse(Playback.canBlend(origin, point, next, 10, 0))
        assertFalse(Playback.canBlend(origin, point, next, 1, 40))
        assertFalse(Playback.canBlend(origin, point, next, 10, 251))
        assertFalse(Playback.canBlend(origin, point, next, 10, -1))
        assertFalse(Playback.canBlend(origin, next, next.axis(0, 2.0), 100, 200))
        assertFalse(Playback.canBlend(origin, point, point, 10, 40))
        assertFalse(Playback.canBlend(origin, point, next.axis(0, 171.0), 10, 40))
    }

    @Test fun rejectReversalOrCornerCutting() {
        val origin = Robot.home
        val point = origin.axis(0, 0.7)
        val forward = origin.axis(0, 8.7)
        assertFalse(Playback.canBlend(origin, point, origin, 10, 100))
        assertFalse(Playback.canBlend(origin, point, point.axis(1, 0.1), 10, 100))
        assertTrue(Playback.canBlend(origin, point, forward.axis(1, 0.5), 10, 100))
        // A 14° bend passes the alignment threshold but cuts >0.10° from the corner.
        assertFalse(Playback.canBlend(origin, point, forward.axis(1, 2.0), 10, 100))
        assertFalse(Playback.canBlend(origin, point.axis(1, 0.8), forward.axis(1, 9.9), 100, 100))
    }
}
