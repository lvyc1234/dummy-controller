package io.github.lvyc1234.dummy

import kotlin.math.*
import org.junit.Assert.*
import org.junit.Test
import java.util.Random

class JogTest {
    private val home=Robot.home
    private val eye=V(cos(-66*RAD)*cos(20*RAD),sin(-66*RAD)*cos(20*RAD),sin(20*RAD))
    private val right=V(-sin(-66*RAD),cos(-66*RAD),0.0)
    private val up=eye cross right
    private val g=Robot.Grab(4,O,right,up)

    @Test fun stationaryFingerCannotChaseEncoders(){
        val j=Jog(home)
        j.follow(g,right*6.0+up*2.0,0,0)
        var q=home
        var packets=0
        repeat(75){n->
            val t=60L*n
            val read=q.mapIndexed{i,x->x+if((n+i)%2==0).02 else -.02}.rounded()
            val step=j.command(read,10,110,0,t)
            if(n>=15)assertNull("new target from noise at $t",step)
            if(step!=null){
                j.accepted(step,t)
                q=step.q
                assertNull(guard(read,q,Locks()))
                assertEquals(home.drop(3),q.drop(3))
                packets++
            }
        }
        assertTrue(packets in 2..14)
        val err=g.point(Robot.forward(q))-g.point(Robot.forward(j.target))
        assertTrue(hypot(err dot right,err dot up)<.12)
        j.follow(g,right*(-2.0),0,4550)
        val resumed=j.command(q,10,110,0,4600)!!
        assertTrue(((g.point(Robot.forward(resumed.q))-g.point(Robot.forward(q))) dot right)<0)
    }

    @Test fun noisyJ5DragSettlesWithoutMovingTheWrist(){
        // Model a command every third input event with one delayed reading.
        repeat(12){seed->
            val random=Random(seed.toLong())
            val j=Jog(home)
            val delta=right*8.0+up*5.0
            var touch=O
            var q=home
            var read=q
            var dest=q
            var v=10.0
            var count=0
            for(n in 0..250){
                val t=n*20L
                val finger=delta*min(1.0,n/60.0)+right*(random.nextDouble()*.30-.15)+up*(random.nextDouble()*.30-.15)
                j.follow(g,finger-touch,0,t)
                touch=finger
                q=Robot.step(q,dest,.02*v/10.0,10)
                if(n%3==1)read=q.map{it+(random.nextInt(5)-2)*.01}.rounded()
                if(n%3!=0)continue
                val step=j.command(read,10,112,0,t)?:continue
                assertTrue("seed $seed moved again at $t",t<2000)
                assertEquals(home.drop(3),step.q.drop(3))
                assertNull(guard(read,step.q,Locks()))
                j.accepted(step,t)
                dest=step.q;v=step.speed;count++
                assertTrue(v in 1.0..10.0)
            }
            assertTrue(count>=10)
            val err=g.point(Robot.forward(q))-g.point(Robot.forward(home))-delta
            assertTrue("seed $seed",hypot(err dot right,err dot up)<.40)
        }
    }

    @Test fun smallStepUsesRefTimingAndKeepsUserCeiling(){
        for(i in 0..5){
            val j=Jog(home)
            val dest=home.axis(i,home[i]+.30)
            j.set(dest,i,100)
            val slow=j.command(home,10,100,0,120)!!
            assertEquals(dest,slow.q)
            assertEquals(.3*Robot.reduction[i]/3.6,slow.speed,.011)
            assertTrue(slow.speed<10)
            val limited=j.command(home,1,55,0,130)!!
            assertEquals(1.0,limited.speed,0.0)
            assertTrue(limited.q.diff(home)<=Robot.rate(i,1)*.055+.005)
            // A rejected write must not consume the input.
            assertEquals(slow,j.command(home,10,100,0,140))
        }
    }

    @Test fun lockUsesRawAngleButCannotWakeMotion(){
        val j=Jog(home)
        val locks=Locks().joint(1)
        j.set(home.axis(0,.3),0,50)
        val actual=home.axis(1,.02)
        val first=j.command(actual,10,80,locks.mask,60)!!
        assertNull(guard(actual,first.q,locks))
        assertEquals(.02,first.q[1],0.0)
        j.accepted(first,60)
        repeat(50){n->
            val read=first.q.axis(1,if(n%2==0)-.02 else .02)
            assertNull(j.command(read,10,80,locks.mask,110+n*50L))
        }
    }

    @Test fun shortHorizonDoesNotPullBackOnStraightDrag(){
        val j=Jog(home)
        j.set(home.axis(0,10.0),0,0)
        val first=j.command(home,10,145,0,50)!!
        j.accepted(first,50)
        assertNull(j.command(home.axis(0,.10),10,60,0,95))
        val next=j.command(home.axis(0,1.3),10,60,0,180)!!
        assertTrue(next.q[0]>first.q[0])
        j.accepted(next,180)
        j.set(home.axis(0,-2.0),0,400)
        val reverse=j.command(next.q,10,60,0,470)!!
        assertTrue(reverse.q[0]<next.q[0])
    }

    @Test fun fineMotionAccumulatesAndSmallHoldNoiseDoesNotRetrigger(){
        val j=Jog(home)
        var q=home
        var count=0
        repeat(60){n->
            val t=20L*n
            j.set(home.axis(5,(n+1)*.005),5,t)
            j.command(q,1,55,0,t)?.let{
                assertTrue(it.q[5]>q[5])
                assertTrue(it.q.diff(q)<=.045)
                j.accepted(it,t);q=it.q;count++
            }
        }
        assertTrue(count>=4)
        repeat(8){n->
            val t=1300+n*60L
            j.command(q,1,55,0,t)?.let{j.accepted(it,t);q=it.q}
        }
        assertEquals(.3,q[5],.10)
        repeat(60){n->
            val t=2200+n*50L
            j.set(home.axis(5,q[5]+if(n%2==0).02 else -.02),5,t)
            assertNull(j.command(q,1,55,0,t))
        }
    }

    @Test fun smallScreenMotionAtSingularPoseDoesNotSwingTheBase(){
        // J3 projects almost on top of the base axis. A tiny slide can have
        // a mathematical solution more than a quarter-turn away.
        val q=listOf(-3.79,-12.90,72.0,16.57,-1.33,-15.06)
        val grip=Robot.Grab(2,O,V(-.25785,.966185,0.0),V(-.309916,-.082709,.947159))
        val j=Jog(q)
        j.follow(grip,V(-.03272,2.59803,-1.88476),0)
        var limited=false
        var pos=q
        repeat(100){n->
            val t=60L*n
            j.command(pos,10,110,0,t){limited=true}?.let{
                j.accepted(it,t);pos=it.q
            }
        }
        assertTrue(limited)
        assertTrue(pos.diff(q)<10.0)
    }

    @Test fun constrainedJ3DoesNotHuntAsLockedJ2Fluctuates(){
        val q=listOf(-15.58,-23.60,117.70,-11.35,-13.90,-1.31)
        val locks=Locks().joint(1)
        val grip=Robot.Grab(2,O,V(-.997554,.06990,0.0),V(-.013187,-.188196,.982043))
        val j=Jog(q)
        j.follow(grip,V(3.41565,-1.16769,4.82064),locks.mask)
        var pos=q
        repeat(200){n->
            val t=60L*n
            val read=pos.axis(1,q[1]+if(n%2==0).02 else -.02).rounded()
            j.command(read,5,110,locks.mask,t)?.let{
                assertTrue("unexpected late correction at $t",n<100)
                assertFalse(locks.conflicts(read,it.q))
                j.accepted(it,t);pos=it.q
            }
        }
    }

    @Test fun rapidBacktrackingSettlesAndNewTravelRestarts(){
        val j=Jog(home)
        var finger=O
        var q=home
        for(n in 1..160){
            val t=20L*n
            val offset=right*(5.0+if(n%2==0).52 else -.52)+up*3.0
            j.follow(g,offset-finger,0,t)
            finger=offset
            if(n%3!=0)continue
            val step=j.command(q,10,110,0,t)
            if(t>1200)assertNull(step)
            if(step!=null){j.accepted(step,t);q=step.q}
        }
        assertTrue(q.diff(home)>1.0)
        j.follow(g,right*3.0,0,3500)
        assertNotNull(j.command(q,10,110,0,3550))
    }
}
