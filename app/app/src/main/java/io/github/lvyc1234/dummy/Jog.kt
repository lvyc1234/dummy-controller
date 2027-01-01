package io.github.lvyc1234.dummy

import kotlin.math.*

// One pointer gesture owns a single replaceable intent. No event queue survives lift.
class Jog(private val start:Q) {
    var target=start
        private set
    private var grab:Robot.Grab?=null
    private var shift=O

    private var axis:Int?=null
    private var filtered=start
    private var touched:Long?=null
    private var issued=start.rounded()
    private var covered:Q?=start
    private var lastSend:Long?=null
    private var previous=start
    private var penultimate=start
    private var tremor=0.0

    private fun distance(a:Q,b:Q)=grab?.let{projected(it,a,b).length()}?:a.diff(b)

    // Smooth only the command input. Never filter feedback, locks, or the ghost.
    private fun capture(t:Long){
        val dt=touched?.let{(t-it).coerceAtLeast(1)}
        // Estimate finger jitter from backtracking. Collinear slow travel adds
        // nothing, so even very small deliberate displacements can accumulate.
        if(dt==null || dt>150)tremor=0.0 else{
            val excess=distance(penultimate,previous)+distance(previous,target)-distance(penultimate,target)
            val limit=if(grab==null)1.0 else 3.0
            val decay=if(excess>tremor)120.0 else 210.0
            tremor+=(excess.coerceIn(0.0,limit)-tremor)*(1.0-exp(-dt/decay))
        }
        penultimate=previous
        previous=target
        val weight=if(dt==null)1.0 else 1.0-exp(-dt/36.0)
        filtered=filtered.mix(target,weight)
        touched=t
    }

    fun set(q:Q,only:Int?=null,t:Long=0){
        target=q.fit();axis=only;capture(t)
    }

    // Work in the projection at touch-down. Re-solving from the last measured
    // position on every event would lose displacement during a slow round trip.
    fun follow(g:Robot.Grab,delta:V,mask:Int,t:Long=0):Boolean {
        val constrained=solve(g,delta,mask)
        capture(t)
        return constrained
    }
    private fun solve(g:Robot.Grab,delta:V,mask:Int):Boolean {
        grab=g
        shift+=delta
        val goal=g.point(Robot.forward(start))+shift
        repeat(12){
            val e=goal-g.point(Robot.forward(target))
            val screen=g.right*(e dot g.right)+g.up*(e dot g.up)
            val distance=screen.length()
            if(distance<0.015)return false
            val result=Robot.follow(target,g,screen*(12.0/distance.coerceAtLeast(12.0)),mask)
            if(result.q.diff(target)<0.00001)return true
            target=result.q
        }
        val e=goal-g.point(Robot.forward(target))
        return hypot(e dot g.right,e dot g.up)>0.25
    }

    private fun projected(g:Robot.Grab,from:Q,to:Q):V {
        val e=g.point(Robot.forward(to))-g.point(Robot.forward(from))
        return g.right*(e dot g.right)+g.up*(e dot g.up)
    }

    private fun aim(a:Q,dest:Q,mask:Int):Q {
        val g=grab
        val b=if(g==null)axis?.let{a.axis(it,dest[it])}?:dest else {
            // Short screen-space steps preserve the picked point's straight path.
            val d=projected(g,a,dest)
            if(d.length()<0.015)a
            else Robot.follow(a,g,d*(10.0/d.length().coerceAtLeast(10.0)),mask).q
        }
        return b.mapIndexed{i,x->if(mask.has(i))a[i] else x}
    }

    data class Step(val q:Q,val speed:Double,val covered:Q?,val wrist:Boolean=false)

    // REF1 J6 is direct drive. Rebuilding a short waypoint from unchanged
    // measurements can leave it permanently stuck at the first fraction of
    // a degree. Advance the existing command in time, but bound tracking error
    // independently of pointer distance, accumulated time and network lag.
    private fun wristStep(a:Q,dest:Q,speed:Int,dt:Double,t:Long):Step? {
        val rate=Robot.rate(5,speed)
        val actual=a[5]
        // A reversal must not extend the old command while the filter decays.
        val delta=(dest[5]-actual).coerceIn(min(0.0,target[5]-actual),max(0.0,target[5]-actual))
        val old=issued[5]
        val lead=rate*dt
        val cap=min(1.8,rate)
        val continuing=lastSend!=null && (old-actual)*delta>0.0
        val elapsed=lastSend?.let{(t-it).coerceIn(0L,100L)*.001}?:0.0
        // Catching a waypoint is not a new touch-down. A jump in the encoder
        // must not open another full lead window on top of the measured jump.
        val forward=lastSend!=null && (target[5]-old)*delta>0.0
        val window=when{
            continuing->min(cap,abs(old-actual)+rate*elapsed)
            forward->min(cap,rate*elapsed)
            else->min(cap,lead)
        }
        val next=round((actual+delta.coerceIn(-window,window))*100)/100
        val final=abs(next-dest[5])<.016
        if(continuing && abs(dest[5]-actual)>=abs(old-actual)){
            // At the lead limit, do not turn encoder noise into repeated sends.
            if((next-old)*delta<=0 || !final && window>=cap && abs(next-old)<.15)return null
        }
        if(abs(next-old)<.015){
            if(final)covered=dest
            return null
        }
        if(abs(next-actual)<.025 && abs(old-actual)<.025)return null
        val q=a.axis(5,next)
        val v=(abs(next-actual)/(.72*dt)).coerceIn(1.0,min(25,speed).toDouble())
        return Step(q,v,if(final)dest else null,true)
    }

    // Once the last waypoint has been sent, only new finger travel may wake
    // motion. Minor changes in the encoder readings cannot reopen the gesture.
    private fun resting(dest:Q,t:Long):Boolean{
        val end=covered?:return false
        if(dest==end)return true
        val g=grab
        val moving=lastSend?.let{t-it<140}==true
        // Screen distances in mm for a grab, joint angles in degrees otherwise.
        val threshold=when{
            g!=null->if(moving)0.14 else 0.36
            moving->0.035
            lastSend==null->0.05
            else->0.10
        }
        return distance(end,dest)<max(threshold,tremor*(if(moving).60 else 1.70))
    }

    private fun activeAxes(mask:Int):Int{
        val g=grab
        val available=63 and mask.inv()
        if(g==null)return axis?.let{available and (1 shl it)}?:available
        val p=Robot.forward(issued)
        val point=g.point(p)
        // The centre of J5, for example, lies on the J4 rotation axis.
        var active=0
        for(i in 0..g.link)if(available.has(i) &&
            (p.axes[i] cross (point-p.frames[i].p)).length()>1e-6)active=active or (1 shl i)
        return active
    }

    fun command(measured:Q,speed:Int,leadMs:Long,mask:Int,t:Long,
                constrained:(Robot.Grab)->Unit={}):Step? {
        val dest=if(t-(touched?:return null)>=65)target else filtered
        val a=measured.fit()
        val dt=leadMs.coerceIn(1L,150L)*.001
        val solo=Robot.ref1 && grab==null && axis==5 && !mask.has(5)
        val wrist=solo&&Robot.directWrist
        // An intentional retreat from a pending wrist target takes precedence
        // over tremor suppression, including immediately after a direction change.
        val retract=wrist && lastSend!=null && abs(issued[5]-a[5])>.10 &&
            (target[5]-issued[5])*sign(issued[5]-a[5])<-.10
        if(!retract && resting(dest,t))return null
        if(wrist)
            return wristStep(a,dest,speed,dt,t)
        // Anchor the IK branch and inactive axes to the last waypoint. Do not
        // pull an independently moving joint back to a stale angle.
        val active=activeAxes(mask)
        val reference=a.mapIndexed{i,x->
            val travel=Robot.rate(i,speed)*dt
            val limit=if(active.has(i))travel+.05 else min(.05,travel)
            if(mask.has(i)||abs(issued[i]-x)>limit)x else issued[i]
        }
        // Use the gesture's locked geometry for IK, then put the raw locked
        // readings back on the wire. Encoder fluctuations at a constrained
        // point must not send another axis searching for a new solution.
        val base=if(mask==0)reference else reference.mapIndexed{i,x->if(mask.has(i))start[i] else x}
        val solution=aim(base,dest,mask)
        val g=grab
        val residual=if(g==null)0.0 else projected(g,solution,dest).length()
        if(g!=null){
            val before=projected(g,base,dest).length()
            // Reject ineffective corrections near a singularity. Use the same
            // 4 mm/rad scale as the damped screen-space Jacobian.
            if(before<.08 || before-residual<=solution.diff(base)*RAD*Robot.screenDamping){
                covered=dest
                if(before>=.36)constrained(g)
                return null
            }
        }
        val goal=if(mask==0)solution else solution.mapIndexed{i,x->if(mask.has(i))a[i] else x}
        val raw=Robot.step(a,goal,dt,speed).rounded()
        val q=raw.mapIndexed{i,x->
            val old=issued[i]
            val withinLead=abs(old-a[i])<=Robot.rate(i,speed)*dt+.005
            val shrinking=(goal[i]-old)*(old-a[i])>=0 && (x-old)*(old-a[i])<0
            when{
                !active.has(i)->reference[i]
                // If a smaller horizon would undo progress on an unchanged
                // path, keep the old waypoint until the arm advances.
                shrinking && !withinLead->return null
                withinLead && (shrinking||abs(x-old)<.015)->old
                else->x
            }
        }
        val final=q.diff(goal)<.016 && residual<.08
        val changed=q.indices.any{i->active.has(i)&&abs(q[i]-issued[i])>=.015}
        val travel=q.indices.maxOf{i->if(active.has(i))abs(q[i]-a[i]) else 0.0}
        if(!changed || travel<.025){
            if(final && q.diff(issued)<.025)covered=dest
            return null
        }
        // REF's speed is the speed of the joint with greatest angular travel.
        // Spread short strokes over the feedback horizon instead of sprinting
        // to each sample at full speed and braking before the next arrives.
        val v=(Playback.durationMs(measured,q,1)/(dt*1000)).coerceIn(1.0,speed.toDouble())
        // A geared J6 uses the normal joint planner but the same fresh
        // release position, independent hold and completion receipts.
        return Step(q,v,if(final)dest else null,solo)
    }

    fun accepted(step:Step,t:Long){
        issued=step.q
        covered=step.covered
        lastSend=t
    }
}
