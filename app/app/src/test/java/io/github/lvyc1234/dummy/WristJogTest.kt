package io.github.lvyc1234.dummy

import kotlin.math.*
import org.junit.Assert.*
import org.junit.Test

class WristJogTest {
    private val home=Robot.home
    private fun ref(block:()->Unit){
        val old=Robot.ref1
        try{Robot.ref1=true;block()}finally{Robot.ref1=old}
    }

    @Test fun heldRingOrSliderDoesNotStayOnFirstWaypoint()=ref{
        for(dir in listOf(-1,1)){
            val j=Jog(home)
            j.set(home.axis(5,dir*20.0),5,0)
            var last=0.0
            val path=mutableListOf<Double>()
            for(t in 0L..1200L step 40L){
                val p=j.command(home,10,88,0,t)?:continue
                val d=dir*p.q[5]
                assertEquals(home.take(5),p.q.take(5))
                assertTrue(p.speed in 1.0..10.0)
                assertTrue(d>last && d<=1.8)
                assertTrue(d<=7.2*(t+88)/1000+.005)
                assertNull(guard(home,p.q,Locks()))
                j.accepted(p,t);last=d;path.add(d)
            }
            println("J6 frozen 28 ms RTT, direction $dir, targets $path")
            assertTrue("stuck at first waypoint: $path",last>1.4)
            assertTrue(path.size in 2..9)
        }
    }

    @Test fun simulatedStaticFrictionThenNormalTracking()=ref{
        for(dir in listOf(-1,1))for(speed in listOf(2,10,25,100)){
            val start=home.axis(5,-.21)
            val dest=start.axis(5,start[5]+dir*5.0)
            val j=Jog(start)
            j.set(dest,5,0)
            var wire=start
            var q=start
            var moving=false
            val watch=WristWatch(start[5],0)
            for(t in 0L..5500L step 40L){
                val actual=q.rounded()
                watch.observed(actual[5],wire[5],t)
                if(actual.diff(dest)<.02)break
                assertFalse("watch expired at $speed/$t",watch.expired(t))
                j.command(actual,speed,88,0,t)?.let{p->
                    assertTrue(p.wrist && p.speed in 1.0..min(25,speed).toDouble())
                    assertTrue(p.q.diff(actual)<=1.806)
                    assertTrue(dir*(p.q[5]-dest[5])<=.0001)
                    assertEquals(actual.take(5),p.q.take(5))
                    wire=p.q;j.accepted(p,t)
                }
                if(abs(wire[5]-q[5])>=1.15)moving=true
                if(moving)q=Robot.step(q,wire,.04,speed)
            }
            assertEquals(dest[5],q[5],.021)
        }
    }
    @Test fun wristNeverExceedsIntentOrLimitsAndReverses()=ref{
        val start=home.axis(5,179.70)
        val j=Jog(start)
        j.set(home.axis(5,220.0),5,0)
        val p=j.command(start,10,88,0,0)!!
        assertEquals(180.0,p.q[5],0.0)
        j.accepted(p,0)
        assertNull(j.command(start,10,88,0,80))
        j.set(start.axis(5,179.6),5,100)
        val back=j.command(start,10,88,0,190)!!
        assertEquals(179.6,back.q[5],.001)
        assertNull(j.command(start,10,88,32,200))
        val slow=Jog(home)
        slow.set(home.axis(5,.14),5,0)
        val fine=slow.command(home,10,88,0,0)!!
        assertEquals(.14,fine.q[5],.001)
        assertTrue(fine.speed<3.0)
        slow.accepted(fine,0)
        assertNull(slow.command(home.axis(5,.03),10,88,0,200))
    }
    @Test fun noiseAndChangingTargetsCannotResetStallClock()=ref{
        val w=WristWatch(-.21,0)
        val sample=listOf(-.19,-.19,-.19,-.16,-.12,-.10,-.07,-.10)
        for(i in 1..46)w.observed(sample[i%sample.size],min(1.59,.42+i*.02),40L*i)
        assertTrue(w.expired(1840))
    }
    @Test fun releaseDiscardsOldSampleAndKeepsOtherTargets()=ref{
        for(pending in listOf(true,false)){
            val w=WristWatch(0.0,100)
            w.release(200,3,pending)
            assertFalse(w.canHold(3))
            assertEquals(!pending,w.canHold(4))
            assertTrue(w.canHold(5))
            val sent=home.axis(5,1.8)
            val q=home.axis(0,.02).axis(5,.41)
            assertEquals(home.axis(5,.41),w.hold(q,sent,Locks()))
            assertNull(w.hold(q.axis(0,.15),sent,Locks()))
            assertNull(w.hold(q,sent,Locks().joint(5)))
            assertNull(w.hold(q.axis(1,-75.0),sent,Locks()))
            assertTrue(w.expired(501))
        }
    }
    @Test fun noRampOnOtherAxesOrUnconfirmedProfile(){
        val old=Robot.ref1
        try{
            for(ref in listOf(false,true))for(i in 0..5){
                if(i==5&&ref)continue
                Robot.ref1=ref
                val j=Jog(home)
                j.set(home.axis(i,home[i]+8),i,0)
                val p=j.command(home,10,88,0,0)!!
                assertFalse(p.wrist)
                j.accepted(p,0)
                assertNull(j.command(home,10,88,0,150))
            }
        }finally{Robot.ref1=old}
    }
}
