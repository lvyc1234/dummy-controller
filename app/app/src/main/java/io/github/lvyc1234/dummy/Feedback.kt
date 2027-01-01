package io.github.lvyc1234.dummy

/**
 * #GETJPOS has no request id. Only one ordinary poll is outstanding. If that poll is
 * lost, a retry is a liveness check only. Drain ambiguous replies and ask again
 * before admitting a sample to the motion controller.
 */
class Feedback {
    var probe=0L
        private set
    var lastRead=0L
        private set
    var estimate=40L
        private set
    var latency=0L
        private set
    var samples=0L
        private set
    private var retries=0
    private var firstProbe=0L
    private var drainUntil=0L
    private var sampleStart=0L
    private var expectingRest=false
    // One optional read between the mode ACK and the first #GETJPOS. Repeat
    // negotiation on each live session, including after a firmware rollback.
    private var checkingSince:Long?=null
    var presetReport=false
        private set
    fun probeRest(t:Long){
        presetReport=false
        checkingSince=t
    }
    fun probeReply(line:String,t:Long):Boolean{
        val start=checkingSince?:return false
        if(!line.startsWith("STATE1 ")&&line!="@rejected")return false
        checkingSince=null
        presetReport=t-start in 0..600&&ControllerFrame.parse(line)?.rest!=null
        return true
    }
    fun probeOverdue(t:Long)=checkingSince?.let{t-it !in 0..600}==true
    val pending get()=firstProbe!=0L
    // A read already on the wire can return a position from before the tap.
    fun nextRequestedSample()=samples+if(pending)2L else 1L
    private val retryAfter get()=if(drainUntil!=0L)330L else (estimate*3+80).coerceIn(235L,330L)
    fun due(t:Long):Boolean {
        checkingSince?.let{if(t-it<600)return false}
        checkingSince=null
        return t>=drainUntil && (probe==0L || retries<2 && t-probe>=retryAfter)
    }
    fun asked(t:Long,rest:Boolean=false){
        expectingRest=rest
        if(!pending)firstProbe=t
        if(probe!=0L)retries++
        probe=t
    }
    fun accept(t:Long,rest:Boolean=false):Boolean{
        if(probe==0L||rest!=expectingRest)return false
        val dt=t-probe
        val started=probe
        probe=0
        if(retries!=0 || dt !in 0L..300L){
            retries=0
            drainUntil=t+50
            return false
        }
        drainUntil=0
        firstProbe=0
        latency=dt
        estimate=if(samples==0L)dt else (estimate*3+dt+2)/4
        lastRead=t
        sampleStart=started
        samples++
        return true
    }
    fun fresh(t:Long)=samples>0 && retries==0 && drainUntil==0L &&
        t-lastRead in 0L..(estimate+70).coerceIn(100L,200L) && t-sampleStart<=320
    fun expired(t:Long,active:Boolean):Boolean {
        val since=if(lastRead!=0L)lastRead else firstProbe
        return since!=0L && t-since>=if(active)1000L else 2000L
    }
    fun leadMs(speed:Int):Long {
        // At high speeds keep the maximum travel after lift no larger than before.
        val cap=(1600L/speed.coerceIn(1,100)).coerceIn(80L,150L)
        return (estimate*2+32).coerceIn(55L,cap)
    }
}
