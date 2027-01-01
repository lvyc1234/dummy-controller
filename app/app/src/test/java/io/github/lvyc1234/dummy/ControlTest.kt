package io.github.lvyc1234.dummy

import org.junit.Test
import org.junit.Assert.*
import org.json.JSONObject
import kotlin.math.abs

class ControlTest {
    @Test fun homeAndRest(){
        val p=Robot.forward(Robot.home)
        assertTrue((p.tip-V(222.0,0.0,307.0)).length()<0.001)
        assertTrue(Robot.safePath(Robot.home,Robot.rest))
        assertTrue(Robot.safePath(Robot.rest,Robot.home))
        assertFalse(Robot.risk(Robot.rest))
    }
    @Test fun jointAndSpan(){
        val two=Locks().link(1).link(2)
        assertEquals(14,two.mask)
        assertEquals(12,two.link(1).mask)
        assertEquals(Locks(0,10),two.joint(2))
        assertEquals(Locks(4,0),two.joint(1))
        assertEquals(32,Locks().link(5).mask)
        assertNotNull(guard(Robot.home,Robot.rest,two))
        assertNull(guard(Robot.home,Robot.rest,Locks().joint(3)))
    }
    @Test fun fastSlowNoCatchup(){
        val base=Robot.home
        var a=base
        repeat(10){a=dragStep(a,a.axis(0,a[0]+6),10,10)}
        assertEquals(1.2,a[0],0.00001)
        assertEquals(a,dragStep(a,a,600,10))
        assertEquals(0.01,dragStep(base,base.axis(1,0.01),10,10)[1],1e-7)
        assertEquals(7.2,Robot.rate(5,10),1e-8)
        assertEquals(15.0,Robot.rate(3,10),1e-8)
        assertEquals(base,dragStep(base,Robot.rest,0,10))
    }
    @Test fun xyzLocked(){
        val a=listOf(12.0,-10.0,100.0,12.0,20.0,-15.0)
        // Independent REF SolveFK matrix product in millimetres.
        val f=Robot.forward(a)
        assertTrue((f.tip-V(187.03841297,44.99054301,280.69460679)).length()<1e-5)
        assertTrue((f.tool.z-V(0.90437348,0.26492914,-0.33454618)).length()<1e-5)
        for(axis in xyz){
            val b=Robot.ik(a,axis*2.0,O,0)!!
            assertTrue((Robot.forward(b).tip-Robot.forward(a).tip-axis*2.0).length()<0.15)
            val r=Robot.ik(a,O,axis*2.0,0)!!
            assertTrue(Robot.legal(r))
        }
        assertNull(Robot.ik(a,X*8.0,O,63))
        assertNull(Robot.ik(a,X*800.0,O,0))
    }
    @Test fun framing(){
        val l=Lines();val a=mutableListOf<String>()
        for(s in listOf("ok 0 -7","@pong","5 180 0 0 0\r\nok\n2","\n"))l.accept(s){a.add(it)}
        assertEquals(listOf("@pong","ok 0 -75 180 0 0 0","ok","2"),a)
        val q=Robot.parse(a[1])!!
        assertEquals(-75.0,q[1],0.0)
        assertEquals(Robot.rest,q.fit())
        assertFalse(Robot.legal(q))
        assertTrue(runCatching{Robot.packet(q,10)}.isFailure)
        assertNull(Robot.parse("ok"))
        assertNull(Robot.parse("ok NaN 0 90 0 0 0"))
        assertNull(Robot.parse("ok 0 0 90 0 0 850"))
    }
    @Test fun wireLimits(){
        assertEquals("&0.00,0.00,90.00,0.00,0.00,0.00,10",Robot.packet(Robot.home,10))
        assertTrue(Robot.packet(Robot.lo,100).length<=62)
        assertFalse(Robot.legal(Robot.home.axis(1,-73.01)))
        assertTrue(validField("中".repeat(21)))
        assertFalse(validField("中".repeat(22)))
        assertFalse(validField("a\nb"))
        assertFalse(validIp("10.0.1.999"))
        assertTrue(validIp("192.168.1.21"))
        assertFalse(validIp("10.1.2.1@host"))
    }
    @Test fun j5ScreenDrag(){
        val g=Robot.Grab(4,O,X,Z)
        val a=listOf(0.0,40.0,90.0,0.0,0.0,0.0)
        val b=listOf(0.0,0.0,50.0,0.0,0.0,0.0)
        val start=g.point(Robot.forward(a));val end=g.point(Robot.forward(b))
        var q=a
        // A slow straight drag across the J5 workspace. Test line error throughout.
        repeat(600){i->
            val r=Robot.follow(q,g,(end-start)*(1.0/600),0)
            assertFalse(r.constrained)
            val next=dragStep(q,r.q,50,10)
            assertTrue(Robot.safePath(q,next))
            q=next
            val error=g.point(Robot.forward(q))-(start+(end-start)*((i+1)/600.0))
            assertTrue("sample $i $error",error.length()<0.5)
            assertEquals(0.0,q[4],0.0);assertEquals(0.0,q[5],0.0)
        }
        assertTrue(q.diff(b)<0.5)
    }
    @Test fun fastWristNeverSkipsAhead(){
        val g=Robot.Grab(4,O,X,Z)
        val start=Robot.home
        var q=start
        repeat(10){
            val goal=Robot.follow(q,g,X*(-6.0)+Z*4.0,0).q
            val next=dragStep(q,goal,10,10)
            for(i in q.indices)assertTrue(abs(q[i]-next[i])<=Robot.rate(i,10)*0.010001)
            q=next
        }
        assertTrue(q.diff(start) in 0.5..1.20001)
        assertEquals(0.0,q[4],0.0)
    }
    @Test fun grabLocked(){
        val g=Robot.Grab(4,O,X,Z)
        val a=Robot.home
        val fixed=Robot.follow(a,g,X+Z,Locks().link(1).mask)
        assertTrue(fixed.constrained);assertEquals(a,fixed.q)
        val partial=Robot.follow(a,g,X,Locks().joint(2).mask)
        assertEquals(a[2],partial.q[2],0.0)
        assertTrue(partial.q[1]>0)
        assertTrue(partial.constrained)
        val lockedWrist=Robot.follow(a,g,X+Z,Locks().link(4).mask)
        assertFalse(lockedWrist.constrained)
        assertTrue(lockedWrist.q[1]!=0.0&&lockedWrist.q[2]!=90.0)
        assertEquals(a,Robot.follow(a,g.copy(link=0),X,0).q)
    }
    @Test fun rotatedCameraAndSurface(){
        val right=V(0.8,0.6,0.0)
        val up=V(-0.36,0.48,0.8)
        val g=Robot.Grab(3,V(80.0,12.0,8.0),right,up)
        val q=Robot.home
        val delta=right*1.5-up*0.8
        val r=Robot.follow(q,g,delta,1)
        assertFalse(r.constrained)
        val residual=g.point(Robot.forward(r.q))-g.point(Robot.forward(q))-delta
        assertTrue(abs(residual dot right)<0.05&&abs(residual dot up)<0.05)
        for(i in listOf(0,4,5))assertEquals(q[i],r.q[i],0.0)
    }
    @Test fun roundTrip(){
        val p=Program("测试",listOf(Point(Robot.home,10,150),Point(Robot.rest,5)))
        val s=p.json().toString()
        assertEquals(p,Program.parse(JSONObject(s)))
        assertTrue(runCatching{Program.parse(JSONObject(s.replace("150","-1")))}.isFailure)
        assertTrue(runCatching{Program.parse(JSONObject(s.replace("90","900")))}.isFailure)
        assertTrue(runCatching{Point(Robot.home,0)}.isFailure)
    }
}
