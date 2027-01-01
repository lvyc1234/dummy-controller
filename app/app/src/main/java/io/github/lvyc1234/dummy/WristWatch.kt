package io.github.lvyc1234.dummy

import kotlin.math.*

/** One REF1 single-axis move, from dispatch through the last hold reply. */
internal class WristWatch(val origin:Double,at:Long,val wantsRest:Boolean=false,
                          private val independent:Boolean=false){
    private var anchor=origin
    private var last=at
    private var releaseAt:Long?=null
    private var afterSample=0L
    private var previous:ControllerFrame?=null
    private var consecutive=0
    private var accepted=false
    var verifying=false
        private set
    val releasing get()=releaseAt!=null
    val complete get()=consecutive>=2

    // Moving the waypoint or seeing the same angle in a new packet is not progress.
    fun observed(actual:Double,goal:Double,t:Long){
        if(round((abs(goal-anchor)-abs(goal-actual))*100)>=15){anchor=actual;last=t}
    }
    fun release(t:Long,samples:Long,pending:Boolean){
        if(releasing)return
        releaseAt=t
        afterSample=samples+if(pending)2 else 1
        consecutive=0
    }
    fun expired(t:Long)=t-last>1800 || (!verifying && releaseAt?.let{t-it>300}==true)
    fun canHold(samples:Long)=releasing && !verifying && consecutive==0 && samples>=afterSample

    fun hold(q:Q,sent:Q,locks:Locks):Q? {
        if(!Robot.inRange(q)||!Robot.ref1||locks.mask.has(5))return null
        if((0..4).any{abs(sent[it]-q[it])>.100001})return null
        // Keep the five previously commanded coordinates exactly. No clipping
        // of the wrist reading, including at its +/-180 degree limits.
        val b=sent.axis(5,q[5])
        return b.takeIf{guard(q,it,locks)==null}
    }

    data class Hold(val q:Q,val speed:Double,val rates:JointSpeeds?)
    fun prepare(samples:Long,q:Q,sent:Q,locks:Locks,speed:Int):Hold?{
        if(!canHold(samples))return null
        val b=hold(q,sent,locks)?:return null
        val v=min(speed,2)
        // & derives the velocity from the *measured* distance. At zero
        // distance it sends 1/51200 rev/s even if the driver's internal ramp
        // is still ahead. Keep an explicit nonzero rate while cancelling it.
        val rates=if(independent)JointSpeeds(listOf(1,1,1,1,1,v)) else null
        // hold() has already checked the locks, the exact legal endpoint and
        // the straight path. The wrist has no displacement from this sample,
        // and every other axis is within 0.10 degrees of its previous target.
        // Check every bend too. A measured arm coordinate can still be one
        // count outside a limit at an intermediate time while returning to it.
        if(rates!=null&&rates.knots(q,b).any{!Robot.inRange(it)||Robot.risk(it)})return null
        return Hold(b,v.toDouble(),rates)
    }

    fun dispatched(t:Long){
        consecutive=0
        if(releasing){
            verifying=true
            last=t
            accepted=!independent
        }
    }
    fun acknowledge(){
        if(verifying&&independent)accepted=true
    }

    // Called exactly once for each accepted poll, never on a UI timer tick.
    fun sample(t:Long,samples:Long,q:Q,sent:Q,f:ControllerFrame?):String?{
        if(expired(t))return timeout()
        if(wantsRest){
            val proof=f?.rest
            if(f==null||proof==null||q!=f.q)return "J6 到位反馈不匹配"
            val prior=previous
            previous=f
            if(!f.enabled)return "主控已停止"
            if(!f.fresh||!proof.recent||proof.session==0L||
                !f.normal)return "J6 主控反馈异常"
            if(prior!=null&&(f.elapsed(prior) !in 1L..1000L||proof.session!=prior.rest?.session))
                return "J6 主控时间或使能轮次异常"
        }
        if(!verifying)observed(q[5],sent[5],t)
        if(samples<afterSample||verifying&&!accepted)return null
        val proof=previous?.rest
        val done=proof==null||proof.settled&&proof.arrival==0&&proof.finish==0
        consecutive=if(done&&Robot.inRange(q)&&sent.diff(q)<=.100001)consecutive+1 else 0
        return null
    }
    fun timeout()=when{
        verifying&&!accepted->"J6 保持指令未获主控确认"
        verifying->"J6 松手后未确认到位"
        releasing->"J6 松手后未取得有效保持位置"
        else->"J6 未见有效进展"
    }
    fun diagnostic(q:Q,sent:Q):String{
        val f=previous
        val state=f?.rest?.let{
            "未到位=${it.arrival} 未完成=${it.finish} · J6 给定 ${f.current[5]} mA · 使能=${f.enabled}"
        }?:"仅位置反馈"
        return "J6 起点 ${origin.f()}° · 已发 ${sent[5].f()}° · 实测 ${q[5].f()}° · $state"
    }
}
