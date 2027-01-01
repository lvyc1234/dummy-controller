package io.github.lvyc1234.dummy

import kotlin.math.*

/** A single explicit J6 move. Unlike &, each joint stops at its own arrival
 * time. Its path is piecewise linear in joint space between those times. */
class JointSpeeds private constructor(private val milli:IntArray){
    constructor(settings:List<Int>):this(settings.map{require(it in 1..100);it*1000}.toIntArray())
    init{require(milli.size==6&&milli.all{it in 1000..100000})}
    private fun rate(i:Int)=Robot.refRate(i,milli[i]/1000.0)
    private fun arrival(from:Q,to:Q,i:Int)=abs(to[i]-from[i])/rate(i)
    fun duration(from:Q,to:Q)=ceil(from.indices.maxOf{arrival(from,to,it)}*1000).toLong()
    fun at(from:Q,to:Q,seconds:Double):Q=from.indices.map{i->
        val delta=to[i]-from[i]
        val travel=seconds.coerceAtLeast(0.0)*rate(i)
        if(travel>=abs(delta))to[i] else from[i]+sign(delta)*travel
    }
    fun knots(from:Q,to:Q):List<Q> =from.indices.map{arrival(from,to,it)}.filter{it>0}.distinct().sorted()
        .map{at(from,to,it)}
    fun check(from:Q,to:Q,locks:Locks):String?{
        if(!Robot.ref1||!Robot.legal(to))return "独立速度需匹配的主控及合法目标"
        if(locks.conflicts(from,to))return "与已锁定角度冲突，已取消"
        var prior=from
        for(q in knots(from,to)){
            if(!Robot.safePath(prior,q))return "独立速度路径靠近底座、地面或其他臂段"
            prior=q
        }
        return null
    }
    fun packet(q:Q):String{
        require(Robot.ref1&&Robot.legal(q))
        val speeds=milli.joinToString(","){if(it%1000==0)(it/1000).toString() else (it/1000.0).f(3)}
        return "J6["+q.joinToString(","){it.f()}+","+speeds+"]"
    }
    companion object {
        // The & planner stretches a small J6 return across the longest arm move.
        // Use the existing 12-field packet only below its lowest speed setting.
        // Reproduce arm timing to 0.001 setting. Do not accelerate a substantial
        // arm move to fit the protocol minimum or exceed the selected rate.
        fun forReturn(from:Q,to:Q,speed:Int):JointSpeeds?{
            if(!Robot.directWrist||!Robot.legal(from)||from[5]==to[5])return null
            val longest=(0..4).maxOf{abs(to[it]-from[it])}
            val setting=(0..4).minOf{i->
                val travel=abs(to[i]-from[i])
                if(travel==0.0)speed.toDouble() else Robot.rate(i,speed)*longest/(travel*.72)
            }.coerceAtMost(speed.toDouble())
            if(abs(to[5]-from[5])*setting>=longest)return null
            val rates=IntArray(6){1000}
            for(i in 0..4){
                val distance=abs(to[i]-from[i])
                val scaled=distance*setting/longest
                if(scaled<1.0&&distance>.100001)return null
                rates[i]=(scaled*1000).roundToInt().coerceIn(1000,speed*1000)
            }
            return JointSpeeds(rates)
        }
    }
}
