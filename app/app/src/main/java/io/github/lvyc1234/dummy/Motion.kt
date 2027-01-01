package io.github.lvyc1234.dummy

import kotlin.math.*

/** A single, cancellable timeline. The clock never promotes an estimate to a reading. */
class Motion(
    private val steps:List<Point>,
    private val repeating:Boolean,
    private val waitForFeedback:Boolean,
    private val recovering:Boolean=false,
    private val exactAxis:Int?=null,
    private val independent:JointSpeeds?=null,
    val preset:Preset?=null
){
    init {require(steps.isNotEmpty()&&(independent==null||steps.size==1&&!repeating))}
    init {if(preset!=null)require(steps.size==1&&!repeating&&!recovering&&exactAxis==null&&
        independent==null&&steps.single().waitMs==0)}

    sealed class Output {
        data class Send(val q:Q,val speed:Double,val independent:JointSpeeds?=null):Output()
        data class Preview(val q:Q):Output()
        data class Failure(val message:String):Output()
        object Complete:Output()
    }
    var index=0
        private set
    var dest:Q?=null
        private set
    var remaining=-1L
        private set
    private var origin=Robot.home
    private var started=0L
    private var duration=0L
    private var lastSample=0L
    private var stable=0
    private var presetSent=false
    private var rates=independent
    val wantsRest get()=presetSent&&preset?.checkController==true
    fun path():List<Q>{
        val b=dest?:return emptyList()
        return listOf(origin)+(rates?.knots(origin,b)?:listOf(b))
    }
    private var dwellUntil=0L
    private var priorFrame=0L
    private var previewTime=0L
    private var carry=0L
    private val point get()=steps[index]

    // Limit recovery and one-axis entry hold the other axes at the *fresh* reading.
    private fun begin(t:Long,q:Q,locks:Locks,live:Boolean,sample:Long):Output? {
        val p=point
        if(recovering){
            if(!Robot.canRecover(q))return Output.Failure("请现场检查各关节零位")
        }else if(!Robot.inRange(q))return Output.Failure("请先点「回到限位」")
        val b=when{
            preset!=null->preset.target(q)
            recovering->q.fit()
            exactAxis!=null->q.fit().axis(exactAxis,p.q[exactAxis])
            else->p.q
        }.let{if(live)it.rounded() else it}
        val jointRates=preset?.speeds(q,b,p.speed)?:independent
        (if(jointRates==null)guard(q,b,locks) else jointRates.check(q,b,locks))?.let{return Output.Failure(it)}
        rates=jointRates
        dest=b;origin=q;started=t;stable=0;lastSample=sample
        priorFrame=t;previewTime=0
        val slowest=Playback.durationMs(q,b,1)
        val travel=if(index==0||waitForFeedback||p.travelMs==0)0L else
            (p.travelMs+carry).coerceIn(0L,slowest)
        carry=0L
        val nominal=Playback.durationMs(q,b,p.speed)
        // Spread slow recorded segments over their original sample interval.
        // Keep the command within the user's speed ceiling, including after lag.
        val speed=if(travel<=nominal)p.speed.toDouble() else
            (ceil(slowest*100.0/travel)/100).coerceIn(1.0,p.speed.toDouble())
        duration=max(nominal,travel)
        if(!live)duration=max(duration,q.indices.maxOf{ceil(abs(b[it]-q[it])*1000/Robot.rate(it,p.speed)).toLong()})
        if(jointRates!=null)duration=jointRates.duration(q,b)
        remaining=duration
        // REF divides by the maximum angular delta. Never send a zero-length MoveJ.
        if(live && q.diff(b)>0.004){
            presetSent=preset!=null
            return Output.Send(b,speed,jointRates)
        }
        if(q.diff(b)<1e-7)stable=2
        return null
    }

    /** At most one packet per call. Live transitions require a usable measurement.
     * No loop over duplicate points can synchronously flood the controller. */
    fun tick(t:Long,q:Q,locks:Locks,live:Boolean,sample:Long,canIssue:Boolean,latency:Long,
             report:ControllerFrame?=null):Output? {
        val b=dest
        if(b==null)return if(!live||canIssue)begin(t,q,locks,live,sample) else null
        val elapsed=t-started
        if(dwellUntil!=0L){
            remaining=-1
            if(live&&sample!=lastSample){
                lastSample=sample
                if(q.diff(b)>0.100001 || !Robot.inRange(q))return Output.Failure("停留时位置偏移，已请求停止")
            }
            if(t<dwellUntil||live&&!canIssue)return null
        }else if(!live){
            previewTime+=(t-priorFrame).coerceIn(0,60);priorFrame=t
            remaining=(duration-previewTime).coerceAtLeast(0)
            if(q.diff(b)>1e-7)return Output.Preview(
                if(remaining==0L)b else rates?.at(origin,b,previewTime*.001)?:origin.mix(b,previewTime.toDouble()/duration))
            if(remaining>0L)return null
        }else{
            remaining=(duration-elapsed).coerceAtLeast(0)
            if(elapsed>duration*2.2+4000)return Output.Failure(
                (preset?.reason(q,b)?:"目标未到位")+"，已请求停止")
            if(presetSent&&preset!=null){
                if(lastSample!=sample){
                    lastSample=sample
                    preset.observe(t,q,b,report)?.let{
                        return Output.Failure("$it · ${preset.reason(q,b)}，已请求停止")
                    }
                }
                return if(canIssue&&preset.arrived)Output.Complete else null
            }
            if(lastSample!=sample){
                lastSample=sample
                stable=if(q.diff(b)<=0.100001 && Robot.inRange(q))stable+1 else 0
            }
            if(!canIssue)return null
            val continuous=!waitForFeedback && point.waitMs==0 && index<steps.lastIndex
            if(continuous){
                val lead=(20+latency/2).coerceAtMost(80L)
                if(remaining>lead)return null
                val next=steps[index+1].q.rounded()
                if(stable==0 || remaining>0 && q.diff(b)>0.004){
                    if(!Playback.canBlend(q,b,next,point.speed,latency)||guard(q,next,locks)!=null)return null
                }
                // Do not subtract the look-ahead from every recorded interval.
                // Keep early/late handoffs on the original timeline within one lead.
                if(point.travelMs>0)carry=(duration-elapsed).coerceIn(-lead,lead)
            }else if(stable<2)return null
        }
        if(point.waitMs>0 && dwellUntil==0L){
            remaining=-1;dwellUntil=t+point.waitMs
            return null
        }
        if(index==steps.lastIndex&&!repeating)return Output.Complete
        if(live&&!canIssue)return null
        index=(index+1)%steps.size
        dwellUntil=0;dest=null
        return begin(t,q,locks,live,sample)
    }
}
