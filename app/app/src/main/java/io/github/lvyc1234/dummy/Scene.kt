package io.github.lvyc1234.dummy

import android.content.Context
import android.opengl.GLES30.*
import android.opengl.GLSurfaceView
import java.nio.*
import java.util.concurrent.atomic.AtomicInteger
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10
import kotlin.math.*

data class Camera(val yaw:Double=-66.0,val pitch:Double=20.0,val zoom:Double=1.0,
                  val panX:Double=0.0,val panY:Double=0.0){
    val eye=V(cos(yaw*RAD)*cos(pitch*RAD),sin(yaw*RAD)*cos(pitch*RAD),sin(pitch*RAD))
    val right=V(-sin(yaw*RAD),cos(yaw*RAD),0.0)
    val up=eye cross right
    val center=V(65.0,0.0,172.0)-right*panX+up*panY
    fun scale(w:Int,h:Int)=min(w/486.0,h/(if(w>h*1.3)445.0 else 504.0))*zoom
    fun matrix(w:Int,h:Int):FloatArray {
        val sx=scale(w,h)*2/w;val sy=scale(w,h)*2/h
        val data=FloatArray(16)
        listOf(right*sx,up*sy,eye*(-0.00065)).forEachIndexed{i,v->
            for(j in 0..2)data[i+j*4]=v[j].toFloat()
            data[12+i]=(-(v dot center)).toFloat()
        }
        data[15]=1f
        return data
    }
}
data class Scene(val q:Q=Robot.home,val goal:Q?=null,val locks:Locks=Locks(),val selected:Int=-1,
    val trail:List<V> = emptyList(),val path:List<V> = emptyList(),val workspace:Boolean=false,
    val cam:Camera=Camera(),val ref1:Boolean=false)

// STLs are in the original Home frame. Match the support, forearm and bare
// wrist spans in both the rendering and the inverse picking transform.
private fun meshScale(i:Int,ref1:Boolean)=when{
    ref1&&i==0->V(1.0,1.0,100.8/75.8)
    ref1&&i==4->V(117.0/115,1.0,1.0)
    ref1&&i>=5->V(62.5/72,1.0,1.0)
    else->V(1.0,1.0,1.0)
}

private fun floats(data:FloatArray):FloatBuffer=ByteBuffer.allocateDirect(data.size*4)
    .order(ByteOrder.nativeOrder()).asFloatBuffer().apply{put(data);position(0)}
data class Pick(val link:Int,val local:V)
class Mesh(ctx:Context,i:Int) {
    private val data:FloatArray
    private var handle=0
    init{
        val name=if(i==0)"base_link" else "link"+i+"_1_1"
        val buf=ByteBuffer.wrap(ctx.assets.open("arm/$name.stl").use{it.readBytes()}).order(ByteOrder.LITTLE_ENDIAN)
        buf.position(80);val count=buf.int
        require(count in 1..100000&&buf.remaining()==count*50)
        // Coordinates are in millimetres at REF Home. Attribute word = material slot.
        data=FloatArray(count*18)
        var n=0
        repeat(count){
            val nx=buf.float;val ny=buf.float;val nz=buf.float
            val material=buf.getShort(buf.position()+36).toInt()
            val shade=when(material){1->2.65f;2->0.63f;3->1.85f;4->4.5f;else->1f}
            repeat(3){
                data[n++]=buf.float;data[n++]=buf.float;data[n++]=buf.float
                data[n++]=nx*shade;data[n++]=ny*shade;data[n++]=nz*shade
            }
            buf.short
        }
        val id=IntArray(1);glGenBuffers(1,id,0);handle=id[0]
        glBindBuffer(GL_ARRAY_BUFFER,handle)
        glBufferData(GL_ARRAY_BUFFER,data.size*4,floats(data),GL_STATIC_DRAW)
    }
    fun draw(){
        glBindBuffer(GL_ARRAY_BUFFER,handle)
        glVertexAttribPointer(0,3,GL_FLOAT,false,24,0)
        glVertexAttribPointer(1,3,GL_FLOAT,false,24,12)
        glDrawArrays(GL_TRIANGLES,0,data.size/6)
    }
    // Möller–Trumbore in the original mesh coordinate frame.
    fun hit(pos:V,dir:V,initial:Double):Double{
        var best=initial
        var n=0
        while(n<data.size){
            val ax=data[n].toDouble();val ay=data[n+1].toDouble();val az=data[n+2].toDouble()
            val bx=data[n+6]-ax;val by=data[n+7]-ay;val bz=data[n+8]-az
            val cx=data[n+12]-ax;val cy=data[n+13]-ay;val cz=data[n+14]-az
            n+=18
            val px=dir.y*cz-dir.z*cy;val py=dir.z*cx-dir.x*cz;val pz=dir.x*cy-dir.y*cx
            val det=bx*px+by*py+bz*pz
            if(abs(det)<1e-8)continue
            val x=pos.x-ax;val y=pos.y-ay;val z=pos.z-az
            val u=(x*px+y*py+z*pz)/det
            if(u<0||u>1)continue
            val qx=y*bz-z*by;val qy=z*bx-x*bz;val qz=x*by-y*bx
            val v=(dir.x*qx+dir.y*qy+dir.z*qz)/det
            if(v<0||v+u>1)continue
            val t=(cx*qx+cy*qy+cz*qz)/det
            if(t>0&&t<best)best=t
        }
        return best
    }
}
class Renderer(private val ctx:Context):GLSurfaceView.Renderer {
    @Volatile var scene=Scene()
    private val frames=AtomicInteger()
    fun takeFrames()=frames.getAndSet(0)
    @Volatile private var meshes=emptyList<Mesh>()
    private var program=0
    private var model=0
    private var tint=0
    private var camera=0
    private var light=0
    private var viewDir=0
    private var width=1;private var height=1
    private val identity=Frame().matrix(O)
    // Keep an independent VBO for each immutable line set. A camera/goal change
    // does not require re-uploading the grid, envelope or the entire program.
    private val lines=IntArray(7)
    private val uploaded=arrayOfNulls<List<V>>(lines.size)
    private var staging=ByteBuffer.allocateDirect(0).order(ByteOrder.nativeOrder()).asFloatBuffer()
    private val axes=xyz.map{listOf(Z,it*126.0+Z)}
    private val axisColors=intArrayOf(0xeb7485,0x63dfa7,0x65aaff)
    private val grid=buildList{
        for(i in -12..12){
            val d=i*35.0
            add(V(d,-420.0,0.0));add(V(d,420.0,0.0))
            add(V(-420.0,d,0.0));add(V(420.0,d,0.0))
        }
    }
    private val envelope=buildList{
        for(i in 0..12)for(j in 0..71)for(k in j..j+1){
            val a=i*PI/24;val b=k*PI/36
            add(V(cos(b)*cos(a)*430,sin(b)*cos(a)*430,109+sin(a)*430))
        }
    }
    fun pick(x:Float,y:Float,w:Int,h:Int):Pick?{
        val s=scene;val c=s.cam;val scale=c.scale(w,h)
        val start=c.center+c.right*((x-w/2)/scale)+c.up*((h/2-y)/scale)+c.eye*1200.0
        val pose=Robot.forward(s.q,s.ref1)
        var d=Double.MAX_VALUE
        var hit=-1
        meshes.forEachIndexed{i,m->
            val f=pose.frames.getOrNull(i-1)?:Frame()
            val scale=meshScale(i,s.ref1)
            fun local(v:V)=V((f.x dot v)/scale.x,(f.y dot v)/scale.y,(f.z dot v)/scale.z)
            val t=m.hit(local(start-f.p)+(Robot.bind.getOrNull(i-1)?:O),local(c.eye*(-1.0)),d)
            if(t<d){d=t;hit=i-1}
        }
        if(hit<0)return null
        val f=pose.frames[hit]
        val delta=start-c.eye*d-f.p
        return Pick(hit,V(f.x dot delta,f.y dot delta,f.z dot delta))
    }
    private fun shader(type:Int,src:String):Int {
        val s=glCreateShader(type)
        glShaderSource(s,src);glCompileShader(s)
        val ok=IntArray(1);glGetShaderiv(s,GL_COMPILE_STATUS,ok,0)
        check(ok[0]!=0){glGetShaderInfoLog(s)}
        return s
    }
    override fun onSurfaceCreated(gl:GL10?,config:EGLConfig?){
        program=glCreateProgram()
        glAttachShader(program,shader(GL_VERTEX_SHADER,"""#version 300 es
            layout(location=0) in vec3 pos;
            layout(location=1) in vec3 normal;
            uniform mat4 model, camera;
            out vec3 N;
            flat out float material;
            void main(){
                N=mat3(model)*normal;
                material=length(normal);
                gl_Position=camera*model*vec4(pos,1.0);
            }"""))
        glAttachShader(program,shader(GL_FRAGMENT_SHADER,"""#version 300 es
            precision highp float;
            in vec3 N;
            flat in float material;
            uniform vec4 tint;
            uniform vec3 eye;
            uniform int lit;
            out vec4 color;
            void main(){
                vec3 c=tint.rgb;
                if(lit==1){
                    vec3 n=normalize(N);
                    vec3 l=normalize(vec3(-0.36,-0.42,0.85));
                    float edge=pow(1.0-clamp(abs(dot(n,eye)),0.0,1.0),3.0);
                    float spec=pow(max(dot(n,normalize(l+eye)),0.0),38.0);
                    c*=min(material,2.65);
                    c*=0.51+0.48*max(0.0,dot(l,n))+0.24*max(0.0,dot(n,eye));
                    c+=vec3(0.13,0.23,0.32)*edge+vec3(0.38)*spec;
                    if(material>4.0)c=vec3(1.0,0.18,0.15);
                }
                color=vec4(c,tint.a);
            }"""))
        glLinkProgram(program);glUseProgram(program)
        model=glGetUniformLocation(program,"model");camera=glGetUniformLocation(program,"camera")
        tint=glGetUniformLocation(program,"tint");light=glGetUniformLocation(program,"lit")
        viewDir=glGetUniformLocation(program,"eye")
        glGenBuffers(lines.size,lines,0)
        uploaded.fill(null)
        meshes=List(7){Mesh(ctx,it)}
        glEnable(GL_DEPTH_TEST);glEnable(GL_BLEND);glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA)
        glEnableVertexAttribArray(0)
        glClearColor(0.037f,0.076f,0.116f,1f)
    }
    override fun onSurfaceChanged(gl:GL10?,w:Int,h:Int){width=w;height=h;glViewport(0,0,w,h)}
    private fun color(hex:Int,alpha:Float=1f){
        glUniform4f(tint,((hex shr 16) and 255)/255f,((hex shr 8) and 255)/255f,(hex and 255)/255f,alpha)
    }
    private fun line(slot:Int,points:List<V>,hex:Int,alpha:Float=1f,type:Int=GL_LINE_STRIP){
        if(points.size<2){uploaded[slot]=null;return}
        glBindBuffer(GL_ARRAY_BUFFER,lines[slot])
        if(uploaded[slot]!==points){
            val n=points.size*3
            if(staging.capacity()<n){
                val count=maxOf(n,staging.capacity()*2)
                staging=ByteBuffer.allocateDirect(count*4).order(ByteOrder.nativeOrder()).asFloatBuffer()
            }
            staging.clear()
            for(v in points)staging.put(v.x.toFloat()).put(v.y.toFloat()).put(v.z.toFloat())
            staging.flip()
            glBufferData(GL_ARRAY_BUFFER,n*4,staging,if(slot<5)GL_STATIC_DRAW else GL_DYNAMIC_DRAW)
            uploaded[slot]=points
        }
        glVertexAttribPointer(0,3,GL_FLOAT,false,12,0)
        color(hex,alpha);glDrawArrays(type,0,points.size)
    }
    override fun onDrawFrame(gl:GL10?){
        val s=scene
        glClear(GL_COLOR_BUFFER_BIT or GL_DEPTH_BUFFER_BIT)
        glUniformMatrix4fv(camera,1,false,s.cam.matrix(width,height),0)
        glUniform3f(viewDir,s.cam.eye.x.toFloat(),s.cam.eye.y.toFloat(),s.cam.eye.z.toFloat())
        glUniformMatrix4fv(model,1,false,identity,0);glUniform1i(light,0)
        glDisableVertexAttribArray(1)
        glLineWidth(1f);line(0,grid,0x244454,0.56f,GL_LINES)
        if(s.workspace)line(1,envelope,0x5aadc6,0.27f,GL_LINES)
        glLineWidth(2f)
        axes.forEachIndexed{i,points->line(i+2,points,axisColors[i])}
        line(5,s.trail,0x39e1c8);line(6,s.path,0xba99ff,0.86f)
        glEnableVertexAttribArray(1)
        fun draw(pose:Pose,ghost:Boolean=false,shadow:Boolean=false){
            glUniform1i(light,if(shadow)0 else 1)
            meshes.forEachIndexed{i,m->
                val j=i-1
                if(ghost&&j<0)return@forEachIndexed
                val scale=meshScale(i,s.ref1)
                val f=pose.frames.getOrNull(j)?:Frame()
                val mat=Frame(f.p,f.x*scale.x,f.y*scale.y,f.z*scale.z).matrix(Robot.bind.getOrNull(j)?:O)
                if(shadow){
                    for(k in 0..3){
                        mat[k*4]+=mat[k*4+2]*0.25f
                        mat[k*4+1]+=mat[k*4+2]*0.24f
                        mat[k*4+2]=if(k==3)0.5f else 0f
                    }
                }
                glUniformMatrix4fv(model,1,false,mat,0)
                when{
                    shadow->color(0x050d14)
                    ghost->color(0xba9dff,0.22f)
                    i==0->color(0x334354)
                    s.locks.links.has(j)->color(0xffa443)
                    j==s.selected->color(0x2ddfce)
                    i%2==0->color(0x35495b)
                    else->color(0x2f3f52)
                }
                m.draw()
            }
        }
        val pose=Robot.forward(s.q,s.ref1)
        draw(pose,shadow=true);draw(pose)
        s.goal?.let{if(it.diff(s.q)>0.05){glDisable(GL_DEPTH_TEST);glEnable(GL_CULL_FACE);draw(Robot.forward(it,s.ref1),true);glDisable(GL_CULL_FACE);glEnable(GL_DEPTH_TEST)}}
        frames.incrementAndGet()
    }
}
