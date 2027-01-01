package io.github.lvyc1234.dummy

import org.junit.Assert.*
import org.junit.Test

class GearTest {
    private val modern="REF1 B 1.0.21 1.0.20 idle 0"
    private val old="REF1 A 1.0.20 1.0.21 idle 2"
    private val unset="GEAR1 0 UNSET 50,-50,-50,-50,-50,-30 E119"
    private val reboot="GEAR1 1 REBOOT 50,-50,-50,-50,-50,-1 F33C"
    private val planned=Gears(listOf(50,-50,-50,-50,-50,-30))
    private val original=Gears.original
    private val tx=mutableListOf<String>()
    private var ends=0
    private val link=GearLink({tx.add(it)},{ends++})
    private fun body(state:String,rev:Long=1,gears:Gears=original)=
        GearFrame.checkLine("GEAR1 $rev $state ${gears.csv}")
    private fun initial(report:String=unset){
        link.read(0)
        assertTrue(link.receive(modern,10))
        assertTrue(link.receive(report,20))
        assertFalse(link.busy)
        assertEquals(listOf("?REF","?GEAR"),tx)
    }
    @Test fun fixedCrcVectorsAndCanonicalIntegers(){
        assertEquals(0x29b1,wireCrc("123456789"))
        val r=GearFrame.parse(unset)!!
        assertTrue(r.writable&&!r.active)
        assertEquals(planned,r.gears)
        assertEquals("#GEAR 0 50,-50,-50,-50,-50,-30 ISO 56E3",r.command(planned))
        assertEquals(GearFrame(1,GearState.REBOOT,original),GearFrame.parse(reboot))
        assertNull(GearFrame.parse(unset.replace("-30","-1")))
        assertNull(GearFrame.parse(unset.lowercase()))
        for(s in listOf("0 SAFE 50,-50,-50,-50,-50,-30","1 UNSET 50,-50,-50,-50,-50,-30",
            "1 SAFE 50,-50,-50,-50,-50,-0","1 SAFE 1,2,3,4,5,-101",
            "1 SAFE 1,2,3,4,5,-01","1 SAFE 1,2,3,4,5,+1","1 SAFE 1,2,3,4,5",
            "1 SAFE 1,2,3,4,5,6,7","1 SAFE 1,2,3,4,5,1.2","1 HACK 1,2,3,4,5,6",
            "4294967296 SAFE 1,2,3,4,5,6","-1 SAFE 1,2,3,4,5,6")){
            assertNull(s,GearFrame.parse(GearFrame.checkLine("GEAR1 $s")))
        }
    }
    @Test fun validateEditorBeforeSigning(){
        val dirs=listOf(true,false,true,false,false,true)
        val ratios=listOf("1","30","50","100","50","30")
        assertEquals("-1,30,-50,100,50,-30",Gears.fromFields(ratios,dirs)!!.csv)
        assertNull(Gears.fromFields(ratios,dirs.drop(1)))
        for(text in listOf("","0","00","010","101","1e2","-3","9.1"," 2","3,5","1\n")){
            assertNull(text,Gears.fromFields(ratios.take(5)+text,dirs))
        }
    }
    @Test fun startupOnlyUsesTheRunningSlot(){
        link.read(10)
        assertTrue(link.receive(old,20))
        assertTrue(link.knownLegacy&&link.allowed&&!link.configured)
        assertEquals(listOf("?REF"),tx)
        link.reset();tx.clear()
        initial()
        assertFalse(link.allowed||link.knownLegacy)
        assertTrue(link.configured)
    }
    @Test fun separateReadbackAndRebootRequiredEvenWhenEditingOnlyJ6(){
        initial()
        val base=link.frame!!
        assertFalse(link.save(base,original,false,30))
        assertTrue(link.save(base,original,true,40))
        assertFalse(link.save(base,original,true,50))
        assertTrue(link.writing&&!link.allowed)
        assertTrue(link.receive(reboot,70))
        assertTrue(link.writing&&!link.allowed)
        assertEquals("?GEAR",tx.last())
        assertTrue(link.receive(reboot,100))
        assertEquals(2,ends)
        assertFalse(link.busy||link.allowed||link.frame!!.writable)
        assertEquals(original,link.frame!!.gears)
        assertEquals(1,tx.count{it.startsWith("#GEAR ")})
        assertTrue(tx.none{it.startsWith("!")})
        link.reset()
        link.read(1000)
        link.receive(modern,1010)
        link.receive(body("SAFE"),1020)
        assertTrue(link.allowed&&link.reference)
        assertFalse(link.save(link.frame!!,original,true,1030))
    }
    @Test fun staleDraftAndLockedControllerCannotWrite(){
        initial(body("SAFE"))
        val base=link.frame!!
        link.read(30)
        link.receive(body("SAFE"),45)
        assertFalse(link.save(base,planned,true,60))
        link.invalidateWrite()
        assertFalse(link.save(link.frame!!,planned,true,75))
        for(reply in listOf(body("BUSY",0),body("BUSY"),body("FAULT"),reboot,body("SAFE",0xffffffffL))){
            link.read(100)
            link.receive(reply,120)
            assertFalse(link.save(link.frame!!,planned,true,150))
        }
        assertEquals(0,tx.count{it.startsWith("#GEAR")})
    }
    @Test fun olderBridgeRejectsNewConfigAndNeverEnables(){
        link.read(0)
        link.receive(modern,10)
        assertFalse(link.receive("ok",11))
        link.receive("@rejected",12)
        assertFalse(link.allowed||link.busy)
        assertNull(link.frame)
        link.read(100)
        link.tick(1600)
        assertFalse(link.allowed||link.busy)
        link.receive(body("SAFE"),1800)
        assertNull(link.frame)
        assertFalse(link.receive("error GEAR BUSY",1900))
    }
    @Test fun noRetryOnLostOrWrongReadback(){
        initial()
        for(line in listOf("",body("REBOOT",2),body("REBOOT",1,planned),"error GEAR busy","@uart_error")){
            link.read(40)
            link.receive(unset,55)
            val count=tx.size
            link.save(link.frame!!,original,true,80)
            link.receive(reboot,90)
            if(line.isEmpty())link.tick(4000) else link.receive(line,110)
            assertFalse(link.busy||link.allowed)
            assertNull(link.frame)
            assertEquals(count+2,tx.size)
            assertEquals("?GEAR",tx.last())
            link.receive(reboot,4100)
            assertNull(link.frame)
        }
    }
    @Test fun directionOrRatioChangeDisablesTheReferenceModel(){
        initial(body("SAFE",1,planned))
        assertTrue(link.allowed&&!link.reference)
        link.read(30)
        link.receive(body("SAFE",2,Gears(listOf(-50,-50,-50,-50,-50,-1))),50)
        assertTrue(link.allowed&&!link.reference)
    }
    private fun mapped(g:Gears,run:()->Unit){
        val oldProfile=Robot.ref1
        val oldGears=Robot.gears
        try{Robot.ref1=true;Robot.gears=g;run()}finally{Robot.ref1=oldProfile;Robot.gears=oldGears}
    }
    @Test fun gearingChangesMotorLimitNotTheJointCoordinates()=mapped(Gears(listOf(-100,80,-50,25,1,-30))){
        assertEquals(listOf(100,80,50,25,1,30),Robot.reduction)
        assertEquals(36.0,Robot.rate(0,100),.00001)
        assertEquals(45.0,Robot.rate(1,100),.00001)
        assertEquals(72.0,Robot.rate(4,100),.00001)
        assertEquals(18.0,Robot.rate(5,100),.00001)
        assertEquals(7.2,Robot.rate(5,10),.00001)
        assertEquals(2000L,Playback.durationMs(Robot.home,Robot.home.axis(0,72.0),100))
        assertEquals("&0.00,0.00,90.00,0.00,0.00,12.50,10",Robot.packet(Robot.home.axis(5,12.5),10))
    }
    @Test fun gearedWristUsesNormalFollowButKeepsExplicitReleaseRate()=mapped(planned){
        val j=Jog(Robot.home)
        j.set(Robot.home.axis(5,25.0),5,0)
        val step=j.command(Robot.home,10,88,0,0)!!
        j.accepted(step,0)
        assertTrue(step.wrist)
        assertNull(j.command(Robot.home,10,88,0,100))
        val watch=WristWatch(0.0,0,true,true)
        watch.release(120,1,false)
        val hold=watch.prepare(2,Robot.home,step.q,Locks(),10)!!
        assertEquals("J6[0.00,0.00,90.00,0.00,0.00,0.00,1,1,1,1,1,2]",hold.rates!!.packet(hold.q))
        assertNull(JointSpeeds.forReturn(Robot.rest.axis(5,.2),Robot.home,10))
    }
    @Test fun gearedWristCannotUseBareShaftBoundaryChatter()=mapped(planned){
        val mode=Preset(true,false,true,true)
        for(i in 1L..5L){
            val good=i%2L==1L
            val q=Robot.home.axis(5,if(good).09 else .11)
            val proof=Arrival(good,true,if(good)0 else 32,0,1)
            val report=ControllerFrame(i*50,q,List(6){0},true,true,true,proof)
            assertNull(mode.observe(i*50,q,Robot.home,report))
            assertFalse(mode.arrived)
        }
    }
}
