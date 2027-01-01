package io.github.lvyc1234.dummy

import org.junit.Test
import org.junit.Assert.*
import kotlin.math.*

class MotionTest {
    private val home=Robot.home
    private val rest=Robot.rest
    private val locks=Locks()
    private fun Motion.poll(t:Long,q:Q,sample:Long=t,fresh:Boolean=true)=
        tick(t,q,locks,true,sample,fresh,40L)
    private fun send(output:Motion.Output?)=output as Motion.Output.Send

    @Test fun outdatedReadingIsNeverAMovement(){
        val m=Motion(listOf(Point(rest,10)),false,false,true)
        val a=rest.axis(1,-75.0)
        assertNull(m.poll(350,a,0,false))
        val fresh=a.axis(0,0.12).axis(2,180.02)
        val out=send(m.poll(475,fresh))
        assertEquals(rest.axis(0,0.12),out.q)
        assertEquals(10.0,out.speed,0.0)
        assertNull(m.poll(600,out.q))
        assertNull(m.poll(620,out.q,600))
        assertSame(Motion.Output.Complete,m.poll(665,out.q))
        val unsafe=Motion(listOf(Point(rest,10)),false,false,true)
        assertTrue(unsafe.poll(700,a.axis(2,181.0)) is Motion.Output.Failure)
    }
    @Test fun commandPresetsNeedMeasurementsEvenAfterEta(){
        for((from,to) in listOf(home to rest,rest to home)){
            val m=Motion(listOf(Point(to,10)),false,false)
            val out=send(m.poll(1,from))
            assertEquals(to,out.q)
            assertEquals(7500L,m.remaining)
            assertNull(m.poll(3751,from.mix(to,0.5)))
            assertEquals(3750L,m.remaining)
            assertNull(m.poll(7501,from.mix(to,0.98)))
            assertEquals(0L,m.remaining)
            assertNull(m.poll(7711,to))
            assertSame(Motion.Output.Complete,m.poll(7791,to))
            val stalled=Motion(listOf(Point(to,10)),false,false)
            send(stalled.poll(20,from))
            assertTrue(stalled.poll(22000,from) is Motion.Output.Failure)
        }
    }
    @Test fun continuousPlaybackAndMandatoryDwell(){
        val b=home.axis(0,1.2)
        val c=home.axis(0,2.4)
        val points=listOf(Point(b,10),Point(c,10))
        val flow=Motion(points,false,false)
        send(flow.poll(0,home))
        assertNull(flow.poll(35,home.axis(0,.3)))
        assertNull(flow.poll(65,home.axis(0,.85),fresh=false))
        assertEquals(c,send(flow.poll(75,home.axis(0,.9))).q)
        assertNull(flow.poll(205,c))
        assertSame(Motion.Output.Complete,flow.poll(245,c))
        val strict=Motion(points,false,true)
        send(strict.poll(0,home))
        assertNull(strict.poll(75,home.axis(0,.9)))
        assertNull(strict.poll(110,b))
        assertEquals(c,send(strict.poll(145,b)).q)
        val dwell=Motion(listOf(Point(b,10,250),Point(c,10)),false,false)
        send(dwell.poll(0,home))
        assertNull(dwell.poll(110,b))
        assertNull(dwell.poll(150,b))
        assertNull(dwell.poll(399,b))
        assertEquals(c,send(dwell.poll(400,b)).q)
    }
    @Test fun replayKeepsSlowGestureAndDoesNotCutCorner(){
        val b=home.axis(0,1.2)
        val next=b.axis(1,1.2)
        val m=Motion(listOf(Point(home,10),Point(b,10,travelMs=500),Point(next,10)),false,false)
        assertNull(m.poll(0,home))
        val out=send(m.poll(1,home))
        assertEquals(2.0,out.speed,.01)
        assertEquals(500,m.remaining)
        assertNull(m.poll(450,home.axis(0,1.05)))
        assertNull(m.poll(480,home.axis(0,1.05)))
        assertEquals(next,send(m.poll(510,b)).q)
        assertTrue(Robot.packet(b,2.65).endsWith(",2.65"))
    }
    @Test fun singleAxisAndLockRevalidate(){
        val latest=home.axis(1,-20.3)
        val m=Motion(listOf(Point(home.axis(2,88.0),5)),false,false,exactAxis=2)
        assertEquals(latest.axis(2,88.0),send(m.poll(100,latest)).q)
        val invalid=Motion(listOf(Point(rest,10)),false,false)
        assertTrue(invalid.tick(110,home,locks.link(1),true,1,true,40) is Motion.Output.Failure)
    }
    @Test fun noZeroLengthOrFlood(){
        val m=Motion(listOf(Point(home,10)),true,false)
        repeat(100){assertNull(m.poll(it.toLong(),home))}
        val noOp=Motion(listOf(Point(home,10)),false,false)
        assertNull(noOp.poll(0,home))
        assertSame(Motion.Output.Complete,noOp.poll(1,home))
    }
    @Test fun jogKeepsScreenIntentWhileMovingIncrementally(){
        val j=Jog(home)
        val g=Robot.Grab(4,O,X,Z)
        val delta=X*8.0+Z*5.0
        j.follow(g,delta,0)
        val ghost=j.target
        assertTrue(ghost.diff(home)>1.0)
        var q=home
        var packets=0
        var next=home
        var velocity=10.0
        repeat(30){
            val t=40L*it
            j.command(q.rounded(),10,110,0,t)?.let{step->
                j.accepted(step,t)
                packets++
                next=step.q
                velocity=step.speed
                for(i in q.indices)assertTrue(abs(q.rounded()[i]-next[i])<=Robot.rate(i,10)*0.110+.0051)
                assertEquals(0.0,next[4],0.0)
                assertEquals(0.0,next[5],0.0)
            }
            q=Robot.step(q,next,.04*velocity/10,10)
            assertEquals(ghost,j.target)
        }
        assertTrue(packets>5)
        val err=g.point(Robot.forward(q))-g.point(Robot.forward(home))-delta
        assertTrue(hypot(err.x,err.z)<.1)
        j.follow(g,delta*(-1.0),0)
        assertTrue(j.target.diff(home)<.1)
        val lock=locks.link(1).mask
        val fixed=Jog(home)
        assertTrue(fixed.follow(g,delta,lock))
        assertNull(fixed.command(home,10,100,lock,0))
    }
    @Test fun feedbackNeedsCleanResponseAfterRetry(){
        val f=Feedback()
        f.asked(100)
        assertTrue(f.accept(145))
        assertTrue(f.fresh(200))
        assertFalse(f.fresh(320))
        f.asked(220)
        assertFalse(f.due(230))
        assertTrue(f.due(560))
        f.asked(560)
        assertFalse(f.accept(580))
        assertFalse(f.accept(600))
        assertFalse(f.fresh(620))
        assertFalse(f.due(620))
        assertTrue(f.due(640))
        f.asked(640)
        assertTrue(f.accept(685))
        assertEquals(2L,f.samples)
        assertEquals(45L,f.latency)
        assertTrue(f.fresh(695))
        assertFalse(f.expired(1684,true))
        assertTrue(f.expired(1685,true))
        assertFalse(f.expired(1685,false))
        assertTrue(f.expired(2685,false))
    }
    @Test fun boundedReadRetriesAndLag(){
        val f=Feedback()
        f.asked(100)
        assertFalse(f.accept(440))
        assertFalse(f.fresh(440))
        assertTrue(f.due(500))
        f.asked(500)
        assertTrue(f.accept(660))
        assertEquals(80L,f.leadMs(100))
        assertEquals(150L,f.leadMs(10))
        f.asked(720)
        for(t in listOf(1060L,1400L)){assertTrue(f.due(t));f.asked(t)}
        assertFalse(f.due(1800))
        assertTrue(f.expired(1800,true))
    }

    @Test fun ringKeepsOtherJointsAtNewestReading(){
        val j=Jog(home)
        j.set(home.axis(1,5.0),1)
        val a=home.axis(0,1.2)
        val b=j.command(a,10,110,0,0)!!.q
        assertEquals(1.2,b[0],0.0)
        assertTrue(b[1]>0.0)
    }
    @Test fun dwellDoesNotCompleteDuringDriftOrMissingFeedback(){
        val m=Motion(listOf(Point(home,10,200)),false,false)
        assertNull(m.poll(1,home))
        assertNull(m.poll(40,home))
        assertNull(m.poll(260,home,40,false))
        assertTrue(m.poll(270,home.axis(0,1.0)) is Motion.Output.Failure)
    }
    @Test fun recordedIntervalsDoNotAccumulateEarlyTransitions(){
        val path=List(12){i-> Point(home.axis(0,i*0.64),10,0,if(i==0)0 else 160)}
        val m=Motion(path,false,false)
        var q=home
        var target=home
        var rate=0.0
        val starts=mutableListOf<Long>()
        for(t in 0L..3000L step 40L){
            q=q.axis(0,min(target[0],q[0]+rate*.04))
            when(val result=m.poll(t,q.rounded())){
                is Motion.Output.Send->{starts+=t;target=result.q;rate=1.2*result.speed}
                Motion.Output.Complete->break
                else->Unit
            }
        }
        assertEquals(11,starts.size)
        assertTrue(abs(starts.last()-starts.first()-1600)<=40)
    }
}
