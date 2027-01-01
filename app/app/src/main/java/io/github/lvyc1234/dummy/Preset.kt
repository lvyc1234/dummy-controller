package io.github.lvyc1234.dummy

import kotlin.math.abs

/** One Home/Rest request, captured at the tap. Hold is resolved again at dispatch. */
class Preset(val home:Boolean,val hold:Boolean=false,private val perAxis:Boolean=false,
             val checkController:Boolean=false){
    val label get()=if(home)"Home" else "休息"
    fun target(from:Q):Q{
        val nominal=if(home)Robot.home else Robot.rest
        return if(hold)nominal.axis(5,from[5]) else nominal
    }
    fun speeds(from:Q,to:Q,speed:Int)=
        if(perAxis&&!hold)JointSpeeds.forReturn(from,to,speed) else null

    private var last:ControllerFrame?=null
    private var consecutive=0
    private data class Reading(val at:Long,val wrist:Double,val strict:Boolean)
    private val recent=ArrayDeque<Reading>()
    var arrived=false
        private set
    var waiting="等待到位"
        private set

    // Called once per accepted post-command measurement, never by an ETA tick.
    fun observe(t:Long,q:Q,b:Q,frame:ControllerFrame?):String?{
        val f=frame.takeIf{checkController}
        val proof=f?.rest
        if(checkController){
            if(f==null||proof==null||q!=f.q)return "主控到位反馈不匹配"
            if(!f.enabled)return "主控已停止"
            if(!f.fresh||!f.normal)return "主控状态异常"
            val prev=last
            if(prev!=null&&(f.elapsed(prev) !in 1L..1000L||proof.session!=prev.rest?.session))
                return "主控时间或使能轮次异常"
            last=f
        }
        val armOk=(0..4).all{abs(q[it]-b[it])<=.100001}&&Robot.inRange(q)
        val wrist=abs(q[5]-b[5])
        val confirmed=proof==null||proof.settled&&proof.arrival==0&&proof.finish==0
        val strict=armOk&&wrist<=.100001&&confirmed
        consecutive=if(strict)consecutive+1 else 0
        // Sparse polling can alternate 0.09 and 0.11 degrees on the bare shaft.
        // Only bridge one-count boundary chatter with actual FINISH and low
        // current. The final sample must still satisfy the full six-axis test.
        if(!Robot.directWrist||proof==null||!armOk||wrist>.150001||proof.finish!=0||
            proof.arrival and 31!=0||abs(f.current[5])>9||!proof.recent||
            (!strict&&proof.arrival!=32))recent.clear()
        else{
            while(recent.isNotEmpty()&&(recent.size>=5||t-recent.first().at>350))recent.removeFirst()
            recent.addLast(Reading(t,q[5],strict))
        }
        arrived=strict&&(consecutive>=2||recent.size==5&&recent.count{it.strict}>=3&&
            recent.maxOf{it.wrist}-recent.minOf{it.wrist}<=.090001)
        waiting=if(strict)"确认到位…" else reason(q,b)
        return null
    }

    fun reason(q:Q,b:Q):String{
        val i=q.indices.maxBy{abs(q[it]-b[it])}
        val delta=abs(q[i]-b[i])
        if(delta>.100001)return "J${i+1} 还差 ${delta.f()}°"
        if(!Robot.inRange(q))return "反馈超出限位"
        val r=last?.rest
        if(r!=null){
            val mask=r.finish or r.arrival
            val axes=(0..5).filter{mask.has(it)}.joinToString("、"){"J${it+1}"}
            if(axes.isNotEmpty())return axes+if(r.finish!=0)" 驱动未完成" else " 主控未到位"
            if(!r.settled)return "主控未确认到位"
        }
        return "等待连续到位反馈"
    }
    fun diagnostic(q:Q,b:Q):String{
        val r=last?.rest
        val errors=q.indices.joinToString(" "){"J${it+1}="+(q[it]-b[it]).f()}
        val state=if(r==null)"" else " · 未到位=${r.arrival} 未完成=${r.finish} · J6 ${last!!.current[5]} mA"
        return "$label 实测−目标(°) $errors · J6 实测 ${q[5].f()}° 目标 ${b[5].f()}°$state"
    }
}
