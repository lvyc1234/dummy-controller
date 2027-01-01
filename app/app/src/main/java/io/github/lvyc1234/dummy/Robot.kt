package io.github.lvyc1234.dummy

import kotlin.math.*
import java.util.Locale

data class V(val x:Double,val y:Double,val z:Double) {
    operator fun plus(b:V)=V(x+b.x,y+b.y,z+b.z)
    operator fun minus(b:V)=V(x-b.x,y-b.y,z-b.z)
    operator fun times(f:Double)=V(x*f,y*f,z*f)
    infix fun dot(b:V)=x*b.x+y*b.y+z*b.z
    infix fun cross(b:V)=V(y*b.z-z*b.y,z*b.x-x*b.z,x*b.y-y*b.x)
    fun length()=sqrt(this dot this)
    fun unit()=this*(1/length().coerceAtLeast(1e-9))
    fun rotate(axis:V,rad:Double)=this*cos(rad)+(axis cross this)*sin(rad)+axis*((axis dot this)*(1-cos(rad)))
    operator fun get(i:Int)=when(i){0->x;1->y;else->z}
}
val O=V(0.0,0.0,0.0)
val X=V(1.0,0.0,0.0)
val Y=V(0.0,1.0,0.0)
val Z=V(0.0,0.0,1.0)
val xyz=listOf(X,Y,Z)
const val RAD=PI/180
data class Frame(val p:V=O,val x:V=X,val y:V=Y,val z:V=Z){
    fun dir(v:V)=x*v.x+y*v.y+z*v.z
    fun turn(axis:V,r:Double)=Frame(p,x.rotate(axis,r),y.rotate(axis,r),z.rotate(axis,r))
    fun matrix(bind:V):FloatArray {
        val t=p-dir(bind)
        return floatArrayOf(x.x.toFloat(),x.y.toFloat(),x.z.toFloat(),0f,
            y.x.toFloat(),y.y.toFloat(),y.z.toFloat(),0f,z.x.toFloat(),z.y.toFloat(),z.z.toFloat(),0f,
            t.x.toFloat(),t.y.toFloat(),t.z.toFloat(),1f)
    }
}
data class Pose(val frames:List<Frame>,val axes:List<V>,val tool:Frame){
    val tip get()=tool.p
    fun euler()=V(atan2(tool.y.z,tool.z.z)/RAD,asin((-tool.x.z).coerceIn(-1.0,1.0))/RAD,atan2(tool.x.y,tool.x.x)/RAD)
}
typealias Q=List<Double>
fun Double.f(n:Int=2)=String.format(Locale.US,"%."+n+"f",this)
fun Q.diff(b:Q)=indices.maxOf { abs(this[it]-b[it]) }
fun Q.mix(b:Q,t:Double)=indices.map { this[it]+(b[it]-this[it])*t }
fun Int.has(i:Int)=this and (1 shl i)!=0
data class Locks(val links:Int=0,val joints:Int=0){
    fun pair(i:Int)=(3 shl i) and 63
    val mask get()=(links or (links shl 1) or joints) and 63
    fun link(i:Int)=copy(links=links xor (1 shl i))
    fun joint(i:Int):Locks {
        if(!mask.has(i))return copy(joints=joints or (1 shl i))
        val remaining=links and ((1 shl i) or ((1 shl i) shr 1)).inv()
        val keep=mask and (1 shl i).inv()
        return Locks(remaining,keep and Locks(remaining).mask.inv())
    }
    fun conflicts(a:Q,b:Q)=a.indices.any {mask.has(it)&&abs(a[it]-b[it])>0.005}
}
object Robot {
    val home=listOf(0.0,0.0,90.0,0.0,0.0,0.0)
    val rest=listOf(0.0,-73.0,180.0,0.0,0.0,0.0)
    private val legacyLo=listOf(-170.0,-73.0,35.0,-180.0,-120.0,-720.0)
    private val legacyHi=listOf(170.0,90.0,180.0,180.0,120.0,720.0)
    private val legacyRatio=listOf(30,30,30,24,30,50)
    val refLo=listOf(-170.0,-73.0,35.0,-180.0,-100.0,-180.0)
    val refHi=listOf(170.0,90.0,180.0,180.0,100.0,180.0)
    @Volatile internal var gears=Gears.original
    internal val directWrist get()=ref1&&gears.directWrist
    @Volatile var ref1=false
        internal set
    val lo get()=if(ref1)refLo else legacyLo
    val hi get()=if(ref1)refHi else legacyHi
    val reduction get()=if(ref1)gears.ratios else legacyRatio
    val localAxes=listOf(Z,Y,Y,X,Y,X)
    private val legacyOffsets=listOf(Z*85.0,X*35.0+Z*24.0,Z*146.0,Z*52.0,X*115.0,X*56.0)
    private val refOffsets=listOf(Z*110.0,X*35.0+Z*24.0,Z*146.0,Z*52.0,X*117.0,X*(56.0*62.5/72))
    val bind=forward(home,false).frames.map { it.p }
    fun forward(q:Q,profile:Boolean=ref1):Pose{
        val offsets=if(profile)refOffsets else legacyOffsets
        var f=Frame()
        val axes=ArrayList<V>(6)
        val frames=ArrayList<Frame>(6)
        for(i in 0..5){
            val axis=f.dir(localAxes[i])
            axes.add(axis)
            f=f.copy(p=f.p+f.dir(offsets[i])).turn(axis,(q[i]-home[i])*RAD)
            frames.add(f)
        }
        return Pose(frames,axes,Frame(f.p+f.x*(if(profile)16.0*62.5/72 else 16.0),f.z*(-1.0),f.y,f.x))
    }
    fun storable(q:Q)=q.size==6&&q.indices.all { q[it] in legacyLo[it]..legacyHi[it] }
    fun legal(q:Q)=q.size==6&&q.indices.all { q[it] in lo[it]..hi[it] }
    // Allow display noise at an end stop. Every transmitted coordinate still has
    // to pass the exact limits in packet(). Only J2 has a wider recovery range.
    fun inRange(q:Q)=q.size==6&&q.diff(q.fit())<=0.100001
    fun canRecover(q:Q)=q.size==6&&inRange(q.axis(1,q[1].coerceIn(lo[1],hi[1])))&&
        q[1] in (lo[1]-5)..(hi[1]+5)
    fun packet(q:Q,speed:Double):String{
        require(legal(q)&&speed in 1.0..100.0)
        val v=if(speed==speed.toInt().toDouble())speed.toInt().toString() else speed.f()
        return "&"+q.joinToString(","){it.f()}+",$v"
    }
    fun packet(q:Q,speed:Int)=packet(q,speed.toDouble())
    private val spacing=Regex("\\s+")
    fun parse(line:String):Q? {
        val parts=line.trim().split(spacing)
        if(parts.size!=7||parts.first()!="ok")return null
        return parts.drop(1).map { it.toDoubleOrNull()?:return null }.takeIf{q->
            q.indices.all { q[it] in lo[it]-5..hi[it]+5 }
        }
    }
    fun refRate(i:Int,speed:Double)=minOf(72*speed.coerceIn(1.0,100.0)/100.0,
        if(i==5)18.0 else 72.0,3600.0/gears.ratios[i])
    fun rate(i:Int,speed:Int)=if(ref1)refRate(i,speed.toDouble())
        else 36.0*speed.coerceIn(1,100)/legacyRatio[i]
    fun step(a:Q,b:Q,dt:Double,speed:Int):Q {
        val duration=a.indices.maxOf { abs(a[it]-b[it])/rate(it,speed) }
        return if(duration<=dt||duration<1e-8)b else a.mix(b,dt.coerceAtLeast(0.0)/duration)
    }
    // Orthographic screen-space Jacobian at the picked point, in mm / radian.
    // A zero local offset grabs a joint centre, never its own rotation.
    const val screenDamping=4.0
    data class Grab(val link:Int,val local:V,val right:V,val up:V){
        fun point(p:Pose)=p.frames[link].let{it.p+it.dir(local)}
    }
    data class Solution(val q:Q,val constrained:Boolean)
    fun follow(q:Q,g:Grab,move:V,locked:Int):Solution {
        val goal=g.point(forward(q))+move
        var cur=q
        var best=q
        var loss=move.length()
        val last=if(g.local==O)g.link-1 else g.link
        val tolerance=max(0.00005,loss*0.0002)
        repeat(10){
            val p=forward(cur)
            val point=g.point(p)
            val e=goal-point
            val ex=e dot g.right;val ey=e dot g.up
            val error=hypot(ex,ey)
            if(error<loss){best=cur;loss=error}
            if(error<tolerance)return Solution(cur,false)
            val u=DoubleArray(6);val v=DoubleArray(6)
            for(i in 0..last)if(!locked.has(i)){
                val dp=p.axes[i] cross (point-p.frames[i].p)
                u[i]=dp dot g.right;v[i]=dp dot g.up
            }
            // Active set removes directions pushing out through a joint stop.
            val dq=DoubleArray(6)
            for(pass in 0..6){
                var xx=screenDamping*screenDamping;var xy=0.0;var yy=xx
                for(i in 0..last){xx+=u[i]*u[i];xy+=u[i]*v[i];yy+=v[i]*v[i]}
                val det=xx*yy-xy*xy
                val a=(ex*yy-ey*xy)/det;val b=(ey*xx-ex*xy)/det
                var changed=false
                for(i in 0..last){
                    dq[i]=(a*u[i]+b*v[i])/RAD
                    if(cur[i]<=lo[i]&&dq[i]<0 || cur[i]>=hi[i]&&dq[i]>0){
                        u[i]=0.0;v[i]=0.0;changed=true
                    }
                }
                if(!changed)break
            }
            val mag=dq.maxOf{abs(it)}
            if(mag<1e-6 || error>loss+0.001)return Solution(best,true)
            val factor=min(1.0,3.0/mag)
            cur=q.indices.map{i->(cur[i]+dq[i]*factor).coerceIn(lo[i],hi[i])}
        }
        return Solution(best,loss>tolerance)
    }
    // Damped least squares in world space. Preserve tool orientation during translation.
    fun ik(q:Q,delta:V,rotation:V,locked:Int):Q? {
        val start=forward(q)
        val goal=start.tip+delta
        val target=if(rotation.length()==0.0)start.tool else start.tool.turn(rotation.unit(),rotation.length()*RAD)
        var cur=q
        repeat(16){
            val p=forward(cur)
            val d=goal-p.tip
            val r=((p.tool.x cross target.x)+(p.tool.y cross target.y)+(p.tool.z cross target.z))*45.0
            if(d.length()<0.12 && r.length()<0.18)return cur
            val cols=(0..5).map { i->
                val a=if(locked.has(i))O else p.axes[i]
                val t=a cross (p.tip-p.frames[i].p)
                doubleArrayOf(t.x,t.y,t.z,90*a.x,90*a.y,90*a.z)
            }
            val error=doubleArrayOf(d.x,d.y,d.z,r.x,r.y,r.z)
            val m=Array(6){i->DoubleArray(7){j->
                (0..5).sumOf { k->cols[i][k]*(if(j==6)error[k] else cols[j][k]) }+if(i==j)16.0 else 0.0
            }}
            for(i in 0..5){
                val pivot=m[i][i]
                for(k in i..6)m[i][k]/=pivot
                for(j in 0..5)if(i!=j){
                    val f=m[j][i]
                    for(k in i..6)m[j][k]-=f*m[i][k]
                }
            }
            cur=cur.indices.map{i->if(locked.has(i))cur[i] else (cur[i]+(m[i][6]/RAD).coerceIn(-3.0,3.0)).coerceIn(lo[i],hi[i])}
        }
        return null
    }
    // Approximate envelope, not a substitute for a physical interlock.
    fun risk(q:Q):Boolean {
        val p=forward(q)
        val f=p.frames
        val pts=listOf(O,f[0].p,f[1].p,f[2].p,f[3].p,f[4].p,p.tip)
        if(pts.drop(3).any {it.z<19})return true
        for(i in 0..2)for(j in i+3..5){
            val a=pts[i];val b=pts[i+1];val c=pts[j];val d=pts[j+1]
            val v=d-c
            for(k in 0..6){
                val w=a+(b-a)*(k/6.0)-c
                val t=((w dot v)/(v dot v)).coerceIn(0.0,1.0)
                if((w-v*t).length() < (if(i==0)56 else 34))return true
            }
        }
        return false
    }
    fun safePath(a:Q,b:Q):Boolean {
        if(!legal(b))return false
        val n=ceil(a.diff(b)/3).toInt().coerceIn(1,480)
        return (1..n).none { risk(a.mix(b,it.toDouble()/n)) }
    }
}
