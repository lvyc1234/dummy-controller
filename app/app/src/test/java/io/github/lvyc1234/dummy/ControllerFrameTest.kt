package io.github.lvyc1234.dummy

import org.junit.Assert.*
import org.junit.Test

class ControllerFrameTest {
    private val good = "STATE1 101 7 1 1 1 1 1 0 0 100,-100,9000,0,0,20 3,-2,1,0,0,0"
    private fun parse(body: String) = ControllerFrame.parse(GearFrame.checkLine(body))

    @Test fun exactFrameAndClockWrap() {
        val f = parse(good)!!
        assertEquals(listOf(1.0,-1.0,90.0,0.0,0.0,0.2),f.q)
        assertTrue(f.normal && f.enabled && f.fresh)
        assertEquals(Arrival(true,true,0,0,7),f.rest)
        assertEquals(102L, f.elapsed(parse(good.replace("101 ", "4294967295 "))!!))
        val disabled = parse("STATE1 1 0 0 0 1 0 0 63 63 0,-7500,18000,0,0,0 0,0,0,0,0,0")!!
        assertFalse(disabled.enabled || disabled.fresh || disabled.rest!!.settled)
        assertFalse(Robot.legal(disabled.q))
    }

    @Test fun invalidReportsCannotBeUsedForArrival() {
        val wire=GearFrame.checkLine(good)
        assertNull(ControllerFrame.parse(wire.replace("9000","9001")))
        assertNull(ControllerFrame.parse(wire+"\r"))
        for (status in listOf("0 1 1 1 1 1 0 0", "1 1 0 1 1 1 0 0",
            "1 0 1 1 1 1 0 0","1 1 1 1 0 1 0 0","1 1 1 1 1 1 1 0",
            "1 1 1 1 1 1 0 64","1 1 1 1 1 1 0 -1","1 1 1 1 1 2 0 0")) {
            assertNull(status,parse(good.replace("7 1 1 1 1 1 0 0",status)))
        }
        for (ms in listOf("00","+1","-1","4294967296","1.0","1 1")) {
            assertNull(ms,parse(good.replace("101 ",ms+" ")))
        }
        for (q in listOf("100,0,0,0,0,0","0,-7900,9000,0,0,0","1,2,3,4,5",
            "1,2,9000,4,5,6,7","1,2,9000,4,+5,6","0,0,9000,0,0,99999")) {
            assertNull(q,parse(good.replace("100,-100,9000,0,0,20",q)))
        }
        assertNull(parse(good.replace("3,-2","10001,-2")))
    }

    @Test fun probeRequiresMatchingTimelyReply() {
        val feedback=Feedback()
        val reply=GearFrame.checkLine(good)
        feedback.probeRest(10)
        assertFalse(feedback.probeReply("ok",11))
        assertTrue(feedback.probeReply(reply,610))
        assertTrue(feedback.presetReport)
        feedback.probeRest(700)
        assertTrue(feedback.probeReply(reply,1301))
        assertFalse(feedback.presetReport)
        feedback.probeRest(1400)
        assertTrue(feedback.probeReply(reply.dropLast(1),1401))
        assertFalse(feedback.presetReport)
    }

    @Test fun archiveFlagSurvivesExportAndLegacyPointProgramsStayUsable() {
        val points=listOf(Point(Robot.home,10,120))
        for (p in listOf(Program("point",points),Program("old",points,true),Program("five",points,true,true))) {
            assertEquals(p,Program.parse(p.json()))
        }
        val invalid=Program("five",points,true,true).json()
        invalid.remove("fromAssist")
        assertTrue(runCatching { Program.parse(invalid) }.isFailure)
    }
}
