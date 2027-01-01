package io.github.lvyc1234.dummy

import org.junit.After
import org.junit.Assert.*
import org.junit.Before
import org.junit.Test
import kotlin.math.*

class WristReleaseTest {
    private val original=Robot.ref1
    private val home=Robot.home
    private val goal=home.axis(5,1.8)
    @Before fun useRef(){Robot.ref1=true}
    @After fun restore(){Robot.ref1=original}
    private fun frame(t:Long,q:Q=home,arrival:Int=0,finish:Int=0,session:Int=1,
                      settled:Boolean=arrival==0&&finish==0):ControllerFrame{
        val proof=Arrival(settled,true,arrival,finish,session.toLong())
        return ControllerFrame(t,q,listOf(2,-215,128,-13,-42,-189),true,true,true,proof)
    }
    private fun begin(pending:Boolean=false)=WristWatch(0.0,0,true,true).apply{
        dispatched(0)
        release(100,3,pending)
    }
    private fun sentHold()=begin().apply{
        assertNull(sample(140,4,home,goal,frame(140,home,32,0)))
        assertNotNull(prepare(4,home,goal,Locks(),10))
        dispatched(140)
    }
    @Test fun sameMeasuredAngleStillNeedsANonzeroIndependentRate(){
        for(speed in listOf(1,2,10,25,100))for(dir in listOf(-1,1)){
            val w=begin()
            val h=w.prepare(4,home,home.axis(5,dir*1.8),Locks(),speed)!!
            assertEquals(home,h.q)
            val v=min(2,speed)
            assertEquals("J6[0.00,0.00,90.00,0.00,0.00,0.00,1,1,1,1,1,$v]",h.rates!!.packet(h.q))
            assertEquals(v.toDouble(),h.speed,0.0)
        }
    }
    @Test fun oldPollEvenIfAtTargetCannotCompleteOrChooseTheHold(){
        val w=begin(true)
        assertNull(w.sample(110,4,goal,goal,frame(110,goal)))
        assertFalse(w.complete)
        assertNull(w.prepare(4,goal,goal,Locks(),10))
        val fresh=home.axis(5,.41)
        assertNull(w.sample(150,5,fresh,goal,frame(150,fresh,32)))
        val h=w.prepare(5,fresh,goal,Locks(),10)!!
        assertEquals(fresh,h.q)
        w.dispatched(150)
        assertNull(w.prepare(6,home,goal,Locks(),10))
        assertTrue(w.verifying&&w.releasing)
        assertFalse(w.expired(490))
    }
    @Test fun holdNeedsItsAckAndTwoNewControllerReports(){
        val w=sentHold()
        for(t in 150L..250L step 50L){
            assertNull(w.sample(t,t,home,home,frame(t)))
            assertFalse(w.complete)
        }
        w.acknowledge()
        assertNull(w.sample(300,300,home,home,frame(300)))
        assertFalse(w.complete)
        // A late FINISH bit from the previous command must not end verification.
        for(t in 350L..1350L step 50L){
            assertNull(w.sample(t,t,home,home,frame(t,home,32,32)))
            assertFalse(w.complete||w.canHold(t))
        }
        assertNull(w.sample(1400,1400,home,home,frame(1400)))
        assertFalse(w.complete)
        assertNull(w.sample(1450,1450,home,home,frame(1450)))
        assertTrue(w.complete)
    }
    @Test fun noSpuriousHoldWhenControllerAlreadyFinished(){
        val w=begin()
        for(i in 4L..5L){
            assertNull(w.sample(100+10*i,i,goal,goal,frame(100+10*i,goal)))
            assertFalse(w.canHold(i))
            assertEquals(i==5L,w.complete)
        }
    }
    @Test fun noSuccessForUnfinishedOrUnsettledOrInaccurateAxis(){
        for(mask in listOf(1,2,4,8,16,32)){
            val w=sentHold()
            w.acknowledge()
            val miss=home.axis(Integer.numberOfTrailingZeros(mask),.21)
            for(f in listOf(frame(200,finish=mask),frame(250,arrival=mask),
                frame(300,settled=false),frame(350,miss),frame(400,miss))){
                assertNull(w.sample(f.stamp,f.stamp,f.q,home,f))
                assertFalse(w.complete||w.canHold(f.stamp))
            }
            assertTrue(w.expired(1941))
        }
    }
    @Test fun controllerFaultsAndOldSessionsNeverFinish(){
        val good=frame(200)
        for(bad in listOf(null,good.copy(rest=null),good.copy(enabled=false),good.copy(fresh=false),
            good.copy(normal=false),good.copy(current=emptyList(),normal=false),good.copy(stamp=140),
            frame(200,session=2),frame(200,session=0),good.copy(q=goal),
            good.copy(rest=good.rest!!.copy(recent=false)))){
            val w=sentHold()
            w.acknowledge()
            assertNotNull(w.sample(200,5,home,home,bad))
            assertFalse(w.complete)
        }
    }
    @Test fun lostAckAndStallAreNotRetried(){
        val w=sentHold()
        assertTrue(w.timeout().contains("指令"))
        assertFalse(w.canHold(800))
        assertTrue(w.expired(1941))
        val stuck=sentHold()
        stuck.acknowledge()
        val q=home.axis(5,.45)
        for(t in 200L..1900L step 50L){
            assertNull(stuck.sample(t,t,q,home,frame(t,q,32)))
            assertFalse(stuck.canHold(t)||stuck.complete)
        }
        assertNotNull(stuck.sample(1941,1941,home,home,frame(1941)))
        val msg=stuck.diagnostic(q,home)
        assertTrue(msg.contains("未到位=32")&&msg.contains("未完成=0")&&msg.contains("0.45"))
    }
    @Test fun armLimitNoiseIsNotAWristCommandOrPermissionToIgnoreLocks(){
        val w=begin()
        val b=Robot.rest.axis(5,-.8)
        val q=Robot.rest.axis(1,-73.01).axis(5,-.27)
        val hold=w.prepare(4,q,b,Locks(),10)!!
        assertEquals(Robot.rest.axis(5,-.27),hold.q)
        assertTrue(Robot.legal(hold.q))
        assertEquals(hold.q,w.prepare(4,q.axis(2,180.02),b,Locks(),10)!!.q)
        assertNull(w.prepare(4,q,b,Locks().joint(1),10))
        assertNull(w.prepare(4,q,b,Locks().joint(5),10))
        assertNull(w.prepare(4,q.axis(0,.11),b,Locks(),10))
        assertNull(w.prepare(4,q.axis(5,180.01),b,Locks(),10))
    }
    @Test fun lackOfReportSupportDoesNotInventAnAcknowledgment(){
        val w=WristWatch(0.0,0,false,true)
        w.release(100,1,false)
        assertNotNull(w.prepare(2,home,goal,Locks(),1)!!.rates)
        w.dispatched(150)
        for(i in 3L..4L)assertNull(w.sample(200+i*20,i,home,home,null))
        assertFalse(w.complete)
        w.acknowledge()
        for(i in 5L..6L)assertNull(w.sample(200+i*20,i,home,home,null))
        assertTrue(w.complete)
    }
    @Test fun followingAReachedWaypointDoesNotRestartTheLeadHorizon(){
        for(dir in listOf(-1,1)){
            val j=Jog(home)
            j.set(home.axis(5,dir*20.0),5,0)
            val p=j.command(home,10,145,0,0)!!
            j.accepted(p,0)
            val q=p.q.axis(5,p.q[5]+dir*.02)
            val next=j.command(q,10,145,0,30)!!
            assertTrue(dir*(next.q[5]-q[5]) in .01..(.03*7.2+.005))
        }
    }
    @Test fun verifyAfterDroppingAnAmbiguousPositionReply(){
        val f=Feedback()
        f.asked(10)
        assertTrue(f.accept(35))
        val w=WristWatch(0.0,35,true,true)
        w.dispatched(35)
        f.asked(55,true)
        w.release(60,f.samples,f.pending)
        assertFalse(f.accept(61)) // a plain position from another poll
        assertTrue(f.accept(67,true))
        assertNull(w.sample(67,f.samples,goal,goal,frame(67,goal)))
        assertFalse(w.canHold(f.samples))
        f.asked(77,true)
        assertTrue(f.accept(90,true))
        val q=home.axis(5,.9)
        assertNull(w.sample(90,f.samples,q,goal,frame(90,q,32)))
        val h=w.prepare(f.samples,q,goal,Locks(),10)!!
        assertEquals("J6[0.00,0.00,90.00,0.00,0.00,0.90,1,1,1,1,1,2]",h.rates!!.packet(h.q))
        w.dispatched(90)
        w.acknowledge()
        for(i in 1L..14L){
            val t=90+i*50
            f.asked(t-22,true)
            assertTrue(f.accept(t,true))
            val missing=if(i<13)32 else 0
            assertNull(w.sample(t,f.samples,q,h.q,frame(t,q,missing,missing)))
            assertEquals(i==14L,w.complete)
        }
    }
}
