package io.github.lvyc1234.dummy

import android.content.Context
import android.opengl.GLSurfaceView
import android.view.*
import android.widget.FrameLayout
import android.graphics.*
import kotlin.math.*

class Viewport(ctx:Context,private val c:Control):FrameLayout(ctx) {
    private val renderer=Renderer(ctx)
    private val gl=GLSurfaceView(ctx).apply{
        setEGLContextClientVersion(3)
        setEGLConfigChooser(8,8,8,0,16,0)
        preserveEGLContextOnPause=true
        setRenderer(renderer);renderMode=GLSurfaceView.RENDERMODE_WHEN_DIRTY
    }
    private var cam=Camera()
    private val dp=resources.displayMetrics.density
    private var seq=-1
    private var angles=c.q
    private var profile=c.refProfile
    private var pose=Robot.forward(angles)
    private var steps=emptyList<Point>()
    private var programPath=emptyList<V>()
    private var frameStart=0L
    // Sample actual GL draws on the UI thread, without requesting extra frames.
    private val sampleFrames=object:Runnable{
        override fun run(){
            if(!isAttachedToWindow)return
            val t=now()
            val dt=(t-frameStart).coerceAtLeast(1L)
            c.fps=(renderer.takeFrames()*1000.0/dt).roundToInt()
            frameStart=t
            postDelayed(this,1000L)
        }
    }
    private val scale get()=cam.scale(width,height).coerceAtLeast(0.001)
    private val paint=Paint(Paint.ANTI_ALIAS_FLAG).apply{strokeCap=Paint.Cap.ROUND;textAlign=Paint.Align.CENTER}
    private val teal=0xff52e5d0.toInt()
    private val amber=0xffffad50.toInt()
    private val colors=intArrayOf(0xffff7f8d.toInt(),0xff6ce3a0.toInt(),0xff6babff.toInt())
    private fun project(v:V):PointF {
        val r=v-cam.center
        return PointF((width*0.5+(r dot cam.right)*scale).toFloat(),(height*0.5-(r dot cam.up)*scale).toFloat())
    }
    private val ringPath=Path()
    private val ringPoints=Array(73){PointF()}
    private val cosines=DoubleArray(73){cos(it*PI/36)}
    private val sines=DoubleArray(73){sin(it*PI/36)}
    private fun ring():Array<PointF>{
        val axis=if(c.mode==0)pose.axes[c.selected] else xyz[c.axis]
        val center=if(c.mode==0)pose.frames[c.selected].p else pose.tip
        val u=(axis cross (if(abs(axis.z)<0.95)xyz[2] else xyz[0])).unit()
        val v=axis cross u
        val radius=max(46.0*scale,41.0*dp)
        val origin=project(center)
        val ux=(u dot cam.right)*radius;val uy=-(u dot cam.up)*radius
        val vx=(v dot cam.right)*radius;val vy=-(v dot cam.up)*radius
        ringPoints.forEachIndexed{i,p->
            p.set((origin.x+ux*cosines[i]+vx*sines[i]).toFloat(),
                (origin.y+uy*cosines[i]+vy*sines[i]).toFloat())
        }
        return ringPoints
    }
    private fun tip(i:Int)=project(pose.tip+xyz[i]*max(72.0,65*dp/scale))
    private val overlay=object:View(ctx){
        override fun onDraw(canvas:Canvas){
            paint.style=Paint.Style.STROKE
            paint.strokeWidth=dp*1.65f
            if(c.showRing&&c.mode!=1&&(c.mode!=0||c.highlight)){
                paint.color=if(c.mode==0)if(c.locks.mask.has(c.selected))amber else teal else colors[c.axis]
                ringPath.rewind()
                ring().forEachIndexed{i,p->if(i==0)ringPath.moveTo(p.x,p.y) else ringPath.lineTo(p.x,p.y)}
                canvas.drawPath(ringPath,paint)
            }
            fun badge(p:PointF,text:String,col:Int,r:Float){
                paint.style=Paint.Style.FILL;paint.color=0xeb102533.toInt()
                canvas.drawCircle(p.x,p.y,r*dp,paint)
                paint.style=Paint.Style.STROKE;paint.color=col;paint.strokeWidth=1.5f*dp
                canvas.drawCircle(p.x,p.y,r*dp,paint)
                paint.style=Paint.Style.FILL;paint.textSize=10.5f*dp;paint.typeface=Typeface.DEFAULT_BOLD
                canvas.drawText(text,p.x,p.y+3.6f*dp,paint)
            }
            for(i in 0..5){
                val p=project(pose.frames[i].p)
                if(c.locks.mask.has(i)||i==c.selected&&c.highlight&&c.mode==0)
                    badge(p,"J"+(i+1),if(c.locks.mask.has(i))amber else teal,12f)
                else {
                    paint.style=Paint.Style.FILL;paint.color=0xb6385268.toInt();canvas.drawCircle(p.x,p.y,3*dp,paint)
                }
            }
            if(c.mode!=0){
                val p=project(pose.tip)
                for(i in 0..2){
                    val end=tip(i)
                    paint.color=colors[i];paint.strokeWidth=dp*(if(c.axis==i)3.5f else 1.5f)
                    canvas.drawLine(p.x,p.y,end.x,end.y,paint)
                    badge(end,"XYZ"[i].toString(),colors[i],if(c.axis==i)13f else 10f)
                }
            }
            val ox=35*dp;val oy=height-40*dp
            xyz.forEachIndexed{i,v->
                val x=(cam.right dot v).toFloat()*21*dp;val y=-(cam.up dot v).toFloat()*21*dp
                paint.color=colors[i];paint.strokeWidth=2*dp;paint.textSize=10*dp
                canvas.drawLine(ox,oy,ox+x,oy+y,paint);canvas.drawText("XYZ"[i].toString(),ox+x*1.38f,oy+y*1.38f+3*dp,paint)
            }
        }
    }
    init{
        addView(gl,LayoutParams(-1,-1));addView(overlay,LayoutParams(-1,-1))
        isClickable=true
    }
    @Suppress("UNUSED_PARAMETER")
    fun refresh(mode:Int=c.mode,axis:Int=c.axis,showRing:Boolean=c.showRing,ref1:Boolean=c.refProfile){
        if(seq!=c.camera.second){
            seq=c.camera.second
            cam=when(c.camera.first){1->Camera(-90.0,0.0);2->Camera(0.0,0.0);3->Camera(-90.0,90.0);else->Camera()}
        }
        if(angles!=c.q||profile!=ref1){
            if(profile!=ref1){steps=emptyList();programPath=emptyList();profile=ref1}
            angles=c.q;pose=Robot.forward(angles,profile)
        }
        val trail=if(c.showPath)c.trail else emptyList()
        val path=if(!c.showPath)emptyList() else if(c.page==1)teachPath(c.active.steps) else c.desired
        val state=Scene(c.q,if(c.showGoal)c.goal else null,c.locks,if(c.highlight&&c.mode==0)c.selected else -1,trail,path,c.workspace,cam,profile)
        if(renderer.scene!=state){renderer.scene=state;gl.requestRender()}
        overlay.invalidate()
    }
    private fun teachPath(points:List<Point>):List<V>{
        // Programs are replaced on edit. During recording only the appended
        // points normally need forward kinematics, even in a long program.
        if(steps!==points){
            programPath=points.mapIndexed{i,p->
                if(steps.getOrNull(i)===p)programPath[i] else Robot.forward(p.q).tip
            }
            steps=points
        }
        return programPath
    }
    private var startX=0f;private var startY=0f
    private var prevX=0f;private var prevY=0f
    private var gap=0f;private var multi=false;private var moved=false
    private var hit=-1;private var grabbed=false
    private var lastTap=0L;private var lastHit=-1
    private var tapX=0f;private var tapY=0f
    private fun PointF.distance(x:Float,y:Float)=hypot(this.x-x,this.y-y)
    private var grab:Robot.Grab?=null
    private fun choose(x:Float,y:Float){
        hit=-1;grabbed=false;grab=null
        if(c.mode==0){
            val nearest=(0..5).minBy{project(pose.frames[it].p).distance(x,y)}
            val dist=project(pose.frames[nearest].p).distance(x,y)
            // The centre always remains grabbable even when an edge-on ring crosses it.
            val center=dist<13*dp
            if(!center&&c.highlight&&c.showRing&&ring().any{it.distance(x,y)<9*dp}){
                grabbed=true
                return
            }
            val pick=if(center)Pick(nearest,O) else renderer.pick(x,y,width,height)
                ?:if(dist<17*dp)Pick(nearest,O) else null
            if(pick!=null){
                hit=pick.link;grabbed=true;c.selectJoint(hit)
                grab=Robot.Grab(hit,pick.local,cam.right,cam.up)
            }
        }else{
            grabbed=renderer.pick(x,y,width,height)!=null
            val i=(0..2).minBy{tip(it).distance(x,y)}
            if(tip(i).distance(x,y)<21*dp){c.axis=i;grabbed=true}
            if(project(pose.tip).distance(x,y)<25*dp)grabbed=true
            if(!grabbed&&c.showRing&&c.mode==2&&ring().any{it.distance(x,y)<12*dp})grabbed=true
        }
        refresh()
    }
    private fun drag(dx:Float,dy:Float,time:Long){
        val d=(cam.right*dx.toDouble()-cam.up*dy.toDouble())*(1/scale)
        grab?.let{c.follow(it,d,time);return}
        if(c.mode==1){
            val a=xyz[c.axis]
            val v=a-cam.eye*(a dot cam.eye)
            c.drag(if(v.length()<0.18)-dy/scale else (d dot v)/(v dot v),time=time)
        }else{
            val center=if(c.mode==0)pose.frames[c.selected].p else pose.tip
            val axis=if(c.mode==0)pose.axes[c.selected] else xyz[c.axis]
            val p=project(center)
            val spoke=cam.right*((prevX-p.x)/scale)-cam.up*((prevY-p.y)/scale)
            val facing=axis dot cam.eye
            val angle=if(abs(facing)>0.22){
                fun lift(v:V)=v-cam.eye*((v dot axis)/facing)
                val a=lift(spoke);val b=lift(spoke+d)
                atan2(axis dot (a cross b),a dot b)/RAD
            }else if(abs(axis.z)>0.7)dx/(dp*2.4) else -dy/(dp*2.4)
            c.drag(angle.coerceIn(-18.0,18.0),time=time)
        }
    }
    override fun onTouchEvent(e:MotionEvent):Boolean{
        val x=e.x;val y=e.y
        when(e.actionMasked){
            MotionEvent.ACTION_DOWN->{
                parent.requestDisallowInterceptTouchEvent(true)
                startX=x;startY=y;prevX=x;prevY=y;multi=false;moved=false
                choose(x,y)
            }
            MotionEvent.ACTION_POINTER_DOWN,MotionEvent.ACTION_MOVE->{
                if(e.pointerCount>=2){
                    val nx=(x+e.getX(1))/2;val ny=(y+e.getY(1))/2;val g=hypot(x-e.getX(1),y-e.getY(1))
                    if(multi&&gap>0){
                        cam=cam.copy(zoom=(cam.zoom*g/gap).coerceIn(0.35,5.0),
                            panX=cam.panX+(nx-prevX)/scale,panY=cam.panY+(ny-prevY)/scale)
                        refresh()
                    }else c.finishDrag()
                    prevX=nx;prevY=ny;multi=true;gap=g;lastTap=0
                }else if(!multi){
                    if(!moved&&hypot(x-startX,y-startY)>3*dp){
                        moved=true;lastTap=0
                        if(grabbed)c.beginDrag(max(e.downTime,e.eventTime-32))
                    }
                    if(moved){
                        if(grabbed)drag(x-prevX,y-prevY,e.eventTime)
                        else{
                            cam=cam.copy(yaw=cam.yaw-(x-prevX)/dp*0.5,pitch=(cam.pitch+(y-prevY)/dp*0.5).coerceIn(-30.0,90.0))
                            refresh()
                        }
                        prevX=x;prevY=y
                    }
                }
            }
            MotionEvent.ACTION_CANCEL,MotionEvent.ACTION_UP->{
                c.finishDrag();parent.requestDisallowInterceptTouchEvent(false)
                if(!multi&&!moved&&e.actionMasked==MotionEvent.ACTION_UP){
                    performClick()
                    if(!grabbed){c.highlight=false;refresh()}
                    if(hit>=0&&hit==lastHit&&now()-lastTap<320&&hypot(x-tapX,y-tapY)<30*dp){
                        c.lock(hit,true);lastTap=0
                    }else{lastTap=now();lastHit=hit;tapX=x;tapY=y}
                }
            }
        }
        return true
    }
    override fun onAttachedToWindow(){
        super.onAttachedToWindow()
        renderer.takeFrames()
        frameStart=now()
        c.fps=0
        postDelayed(sampleFrames,1000L)
    }
    override fun onDetachedFromWindow(){
        removeCallbacks(sampleFrames)
        c.finishDrag()
        super.onDetachedFromWindow()
    }
    override fun performClick():Boolean{super.performClick();return true}
}
