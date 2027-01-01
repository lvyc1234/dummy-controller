package io.github.lvyc1234.dummy

import org.junit.After
import org.junit.Assert.*
import org.junit.Before
import org.junit.Test

class PresetTest {
    private val original=Robot.ref1
    private val home=Robot.home
    private val rest=Robot.rest
    @Before fun useRef(){Robot.ref1=true}
    @After fun restore(){Robot.ref1=original}
    private fun move(home:Boolean,hold:Boolean=false,proof:Boolean=true,speed:Int=10)=
        Motion(listOf(Point(if(home)Robot.home else Robot.rest,speed)),false,false,
            preset=Preset(home,hold,true,proof))
    private fun Motion.poll(t:Long,q:Q,frame:ControllerFrame?=null,sample:Long=t,fresh:Boolean=true,
                            locks:Locks=Locks())=tick(t,q,locks,true,sample,fresh,35,frame)
    private fun report(q:Q,t:Long,missing:Int=0,finish:Int=0,ma:Int=6):ControllerFrame{
        return ControllerFrame(t,q,listOf(2,90,0,0,120,ma),true,true,true,
            Arrival(missing==0&&finish==0,true,missing,finish,1))
    }
    @Test fun smallReturnsUseOnePacketAtTheMinimumSetting(){
        for(toHome in listOf(true,false)){
            val from=(if(toHome)rest else home).axis(5,if(toHome).20 else -.20)
            val to=if(toHome)home else rest
            val m=move(toHome)
            assertFalse(m.wantsRest)
            val cmd=m.poll(1,from) as Motion.Output.Send
            assertTrue(m.wantsRest)
            assertEquals(to,cmd.q)
            val joint=cmd.independent!!
            val packet=joint.packet(to)
            assertEquals("J6["+to.joinToString(","){it.f()}+",1,8.111,10,1,1,1]",packet)
            assertEquals(0.0,joint.at(from,to,.3)[5],1e-6)
            assertEquals(12501L,m.remaining)
            assertNull(m.poll(12400,to,report(to,12400,32,32)))
            assertTrue(m.preset!!.waiting.contains("J6"))
            assertNull(m.poll(12560,to,report(to,12560)))
            assertNull(m.poll(12599,to,sample=12560))
            assertSame(Motion.Output.Complete,m.poll(12630,to,report(to,12630)))
        }
    }
    @Test fun noSilentChangeToOtherPaths(){
        val from=rest.axis(5,57.66)
        val out=move(true).poll(1,from) as Motion.Output.Send
        assertNull(out.independent)
        assertEquals(0.0,out.q[5],0.0)
        assertNull(JointSpeeds.forReturn(rest,home,10))
        assertNull(JointSpeeds.forReturn(rest.axis(5,.2).axis(3,1.0),home,10))
        val edge=rest.axis(1,-73.10).axis(5,.01)
        assertNull((move(true).poll(1,edge) as Motion.Output.Send).independent)
        assertNull(JointSpeeds.forReturn(rest.axis(5,9.0),home,10))
        assertNull(Preset(true).speeds(rest.axis(5,.2),home,10))
        assertTrue(move(true).poll(2,from,locks=Locks().joint(5)) is Motion.Output.Failure)
        val recording=Motion(listOf(Point(home,10)),false,false)
        assertNull((recording.poll(3,rest.axis(5,.2)) as Motion.Output.Send).independent)
        assertFalse(recording.wantsRest)
        Robot.ref1=false
        assertNull(JointSpeeds.forReturn(rest.axis(5,.2),home,10))
    }
    @Test fun holdUsesDispatchReadingAndStillChecksTheWrist(){
        for(toHome in listOf(false,true)){
            val m=move(toHome,true)
            val from=if(toHome)rest else home
            assertNull(m.poll(1,from.axis(5,57.64),fresh=false))
            val cmd=m.poll(50,from.axis(5,57.66),locks=Locks().joint(5)) as Motion.Output.Send
            val to=(if(toHome)home else rest).axis(5,57.66)
            assertEquals(to,cmd.q)
            assertNull(cmd.independent)
            repeat(4){
                val q=to.axis(5,57.85)
                assertNull(m.poll(13000L+it*50,q,report(q,13000L+it*50,32)))
            }
            assertNull(m.poll(13250,to,report(to,13250)))
            assertSame(Motion.Output.Complete,m.poll(13300,to,report(to,13300)))
        }
        assertTrue(move(true,true).poll(50,rest.axis(5,180.05)) is Motion.Output.Failure)
    }
    @Test fun controllerAndPhoneMustBothConfirm(){
        val m=move(true)
        m.poll(1,rest)
        val rounded=home.axis(5,.10)
        repeat(6){
            val t=12550L+it*50
            assertNull(m.poll(t,rounded,report(rounded,t,32)))
        }
        val outside=home.axis(5,.2)
        repeat(4){
            val t=12900L+it*50
            assertNull(m.poll(t,outside,report(outside,t)))
        }
        val stopped=report(outside,13200).copy(enabled=false)
        val error=m.poll(13200,outside,stopped) as Motion.Output.Failure
        assertTrue(error.message.contains("主控已停止")&&error.message.contains("J6 还差 0.20°"))
    }
    @Test fun lowCurrentWristChatterNeedsThreeRealArrivalsIncludingTheLast(){
        val m=move(false)
        m.poll(1,home.axis(5,.2))
        for(i in 0..4){
            val t=12600L+i*50
            val ok=i%2==0
            val q=rest.axis(5,if(ok).09 else .11)
            val out=m.poll(t,q,report(q,t,if(ok)0 else 32))
            if(i<4)assertNull(out) else assertSame(Motion.Output.Complete,out)
        }
    }
    @Test fun noChatterExceptionForDriftLoadMissingFinishOrArmError(){
        for(kind in listOf("range","span","current","finish","arm","late","holdError")){
            val m=move(true)
            m.poll(1,rest.axis(5,.2))
            repeat(9){i->
                val t=12600L+i*if(kind=="late")100 else 45
                val good=i%2==0
                val x=if(good){if(kind=="span")-.05 else .09}
                    else if(kind=="range").16 else .11
                val q=home.axis(5,x).axis(0,if(!good&&kind=="arm").12 else 0.0)
                val f=report(q,t,if(good||kind=="holdError")0 else 32,
                    if(!good&&kind=="finish")32 else 0,if(kind=="current")10 else 5)
                assertNull(kind,m.poll(t,q,f))
            }
        }
    }
    @Test fun armErrorRemainsVisibleEvenAtTheRestLimit(){
        val m=move(false)
        m.poll(10,home)
        val q=rest.axis(1,-73.12)
        assertNull(m.poll(13000,q,report(q,13000,2)))
        assertTrue(m.preset!!.waiting.contains("J2"))
        val error=m.poll(32000,q) as Motion.Output.Failure
        assertTrue(error.message.contains("J2 还差 0.12°"))
        assertTrue(m.preset!!.diagnostic(q,rest).contains("J2=-0.12"))
    }
    @Test fun staleRepliesAndNewEnableCannotCompleteAnOldRequest(){
        for(kind in listOf("stamp","session","lost","fault","stale")){
            val m=move(true)
            m.poll(10,rest)
            assertNull(m.poll(12550,home,report(home,12550)))
            val f=report(home,12600)
            val next=when(kind){
                "stamp"->f.copy(stamp=12550)
                "session"->f.copy(rest=f.rest!!.copy(session=2))
                "lost"->null
                "fault"->f.copy(normal=false)
                else->f.copy(fresh=false)
            }
            assertTrue(kind,m.poll(12600,home,next) is Motion.Output.Failure)
        }
    }
    @Test fun oldBridgeRemainsStrictAndNoOpDoesNotSend(){
        val m=move(false,proof=false)
        m.poll(1,home)
        assertFalse(m.wantsRest)
        repeat(6){i->assertNull(m.poll(12600L+i*50,rest.axis(5,if(i%2==0).09 else .11)))}
        assertNull(m.poll(12910,rest))
        assertSame(Motion.Output.Complete,m.poll(12960,rest))
        val n=move(false,true)
        val q=rest.axis(5,52.3)
        assertNull(n.poll(1,q))
        assertFalse(n.wantsRest)
        assertSame(Motion.Output.Complete,n.poll(2,q, sample=1))
    }
    @Test fun feedbackIsMatchedByTypeAndCrc(){
        val f=Feedback()
        f.asked(10,true)
        assertFalse(f.accept(30))
        assertTrue(f.pending)
        assertTrue(f.accept(55,true))
        f.asked(70)
        assertFalse(f.accept(91,true))
        assertTrue(f.accept(110))
        val line="STATE1 14850 1 1 1 1 1 1 0 0 0,0,9000,0,0,0 2,-215,128,-13,-42,6 793F"
        val a=ControllerFrame.parse(line)!!
        assertTrue(a.enabled&&a.fresh&&a.rest!!.settled)
        assertEquals(home,a.q)
        assertNull(ControllerFrame.parse(line.replace("9000","9010")))
    }
    @Test fun sessionProbeCannotActAsAnArrivalOrLeakAcrossRollback(){
        val ack="STATE1 1000 0 0 0 1 0 0 63 63 0,-7300,18000,0,0,20 0,0,0,0,0,0 5796"
        val f=Feedback()
        f.probeRest(10)
        assertFalse(f.due(20))
        assertFalse(f.probeReply("ok",25))
        assertTrue(f.probeReply(ack,50))
        assertTrue(f.presetReport)
        assertEquals(0L,f.samples)
        assertFalse(f.fresh(50))
        assertTrue(f.due(50))
        f.probeRest(100)
        assertFalse(f.presetReport)
        assertTrue(f.probeReply("@rejected",150))
        assertFalse(f.presetReport)
        assertTrue(f.due(150))
        f.probeRest(200)
        assertFalse(f.due(799))
        assertTrue(f.due(800))
        assertFalse(f.probeReply(ack,810))
        assertFalse(f.presetReport)
        f.probeRest(900)
        assertTrue(f.probeReply(ack.dropLast(1)+"Z",960))
        assertFalse(f.presetReport)
    }
    @Test fun heldPositionMustBeRequestedAfterTheTap(){
        val f=Feedback()
        assertEquals(1L,f.nextRequestedSample())
        f.asked(5)
        val required=f.nextRequestedSample()
        assertTrue(f.accept(30))
        assertTrue(f.samples<required)
        f.asked(44)
        assertTrue(f.accept(86))
        assertEquals(required,f.samples)
    }
}
