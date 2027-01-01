package io.github.lvyc1234.dummy

import android.content.pm.ActivityInfo
import android.content.res.Configuration
import android.os.Bundle
import android.net.wifi.WifiManager
import android.os.Build
import androidx.activity.ComponentActivity
import androidx.activity.compose.*
import androidx.activity.viewModels
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.*
import androidx.compose.material.icons.automirrored.filled.List
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.geometry.Offset
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.*
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.text.font.*
import androidx.compose.ui.text.input.*
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.*
import androidx.compose.ui.viewinterop.AndroidView

val ink=Color(0xff080f18)
val panel=Color(0xff111f2e)
val tile=Color(0xff1b3043)
val mint=Color(0xff52e5cf)
val bright=Color(0xffe4f0fa)
val muted=Color(0xff99afc5)
val violet=Color(0xffc2abff)
val amber=Color(0xffffb65d)
val red=Color(0xffff737e)
val shape=RoundedCornerShape(14.dp)
class MainActivity:ComponentActivity(){
    private val c:Control by viewModels()
    override fun onCreate(savedInstanceState:Bundle?){
        super.onCreate(savedInstanceState)
        setContent{
            val realtimeWifi=c.foreground&&c.ready&&c.wire is Wifi&&
                (c.live||c.syncing)
            DisposableEffect(realtimeWifi){
                val lock=if(realtimeWifi)runCatching{
                    val wifi=applicationContext.getSystemService(WifiManager::class.java)
                    @Suppress("DEPRECATION")
                    val mode=if(Build.VERSION.SDK_INT>=29)WifiManager.WIFI_MODE_FULL_LOW_LATENCY
                        else WifiManager.WIFI_MODE_FULL_HIGH_PERF
                    wifi.createWifiLock(mode,"DummyControl.realtime").apply{acquire()}
                }.getOrNull() else null
                onDispose{if(lock?.isHeld==true)runCatching{lock.release()}}
            }
            MaterialTheme(colorScheme=darkColorScheme(primary=mint,onPrimary=ink,surface=panel,background=ink,
                onSurface=bright,onBackground=bright,onSurfaceVariant=muted,outline=tile)){
                val wide=LocalConfiguration.current.orientation==Configuration.ORIENTATION_LANDSCAPE
                var tools by remember(wide,c.page){mutableStateOf(false)}
                BackHandler(c.sidebar||tools||c.page!=3){
                    if(c.sidebar)c.sidebar=false else if(tools)tools=false else {c.finishDrag();c.page=3}
                }
                Column(Modifier.fillMaxSize().background(ink).safeDrawingPadding()){
                    if(!wide||c.page!=0)Header(c,wide){
                        c.finishDrag()
                        requestedOrientation=if(wide)ActivityInfo.SCREEN_ORIENTATION_PORTRAIT else ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE
                    }
                    Box(Modifier.fillMaxWidth().weight(1f)){
                        Row(Modifier.fillMaxSize()){
                            if(wide&&c.page==0){
                                Column(Modifier.fillMaxHeight().width(76.dp).padding(4.dp),verticalArrangement=Arrangement.spacedBy(4.dp)){
                                    Chip("停止",Modifier.fillMaxWidth(),red,true,height=46){c.stop()}
                                    Chip("竖屏",Modifier.fillMaxWidth(),height=36){
                                        c.finishDrag();requestedOrientation=ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                                    }
                                    Chip(if(tools)"收起" else "面板",Modifier.fillMaxWidth(),mint,tools,height=39){c.finishDrag();tools=!tools}
                                    Box(Modifier.weight(1f).align(Alignment.CenterHorizontally)){Nav(c,true)}
                                }
                            }else if(wide)Nav(c,true)
                            Column(Modifier.weight(1f)){
                                Box(Modifier.weight(1f)){
                                    when(c.page){
                                        0->ControlPage(c,wide,tools)
                                        1->Teach(c,wide)
                                        2->Terminal(c)
                                        else->Settings(c)
                                    }
                                }
                                if(!wide)Nav(c,false)
                            }
                        }
                        if(c.sidebar){
                            Box(Modifier.fillMaxSize().background(Color.Black.copy(alpha=.46f)).clickable{c.sidebar=false})
                            if(wide&&c.page==0)Chip("停止",Modifier.align(Alignment.TopStart).padding(4.dp).width(68.dp),red,true,height=46){c.stop()}
                            Box(Modifier.align(Alignment.CenterEnd).fillMaxHeight().widthIn(max=342.dp).fillMaxWidth(.9f)
                                .background(panel,RoundedCornerShape(topStart=22.dp,bottomStart=22.dp))){
                                Sidebar(c)
                            }
                        }
                        if(c.banner.isNotEmpty())Text(c.banner,Modifier.align(Alignment.TopCenter).padding(10.dp)
                            .background(Color(0xff283f55),shape).border(1.dp,mint.copy(alpha=.4f),shape)
                            .padding(horizontal=16.dp,vertical=11.dp),color=bright,fontSize=14.sp)
                    }
                }
            }
        }
    }
    override fun onResume(){super.onResume();c.foreground=true}
    override fun onPause(){c.background();super.onPause()}
    override fun onDestroy(){
        if(isFinishing)c.disconnect()
        super.onDestroy()
    }
}
@Composable fun Txt(s:String,col:Color=bright,size:Int=14,bold:Boolean=false,mono:Boolean=false,m:Modifier=Modifier){
    Text(s,m,color=col,fontSize=size.sp,lineHeight=(size+5).sp,fontWeight=if(bold)FontWeight.SemiBold else FontWeight.Normal,
        fontFamily=if(mono)FontFamily.Monospace else FontFamily.Default)
}
@Composable fun Chip(label:String,m:Modifier=Modifier,col:Color=bright,active:Boolean=false,icon:ImageVector?=null,
                     height:Int=40,click:()->Unit){
    val fg=if(active)ink else col
    Row(m.height(height.dp).clip(RoundedCornerShape(11.dp)).background(if(active)col else tile)
        .clickable(onClick=click).padding(horizontal=8.dp),horizontalArrangement=Arrangement.Center,verticalAlignment=Alignment.CenterVertically){
        if(icon!=null){Icon(icon,label,Modifier.size(18.dp),tint=fg);if(label.isNotEmpty())Spacer(Modifier.width(4.dp))}
        if(label.isNotEmpty())Text(label,color=fg,fontWeight=FontWeight.Medium,fontSize=13.sp,maxLines=1,overflow=TextOverflow.Ellipsis)
    }
}
@Composable fun Line(m:Modifier=Modifier,body:@Composable RowScope.()->Unit){
    Row(m.fillMaxWidth(),horizontalArrangement=Arrangement.spacedBy(7.dp),verticalAlignment=Alignment.CenterVertically,content=body)
}
@Composable fun Block(m:Modifier=Modifier,body:@Composable ColumnScope.()->Unit){
    Column(m.fillMaxWidth().background(panel,shape).padding(13.dp),verticalArrangement=Arrangement.spacedBy(10.dp),content=body)
}
@Composable fun Toggle(label:String,on:Boolean,update:(Boolean)->Unit){
    Line{Txt(label,m=Modifier.weight(1f));Switch(on,update)}
}
@Composable fun Field(label:String,value:String,m:Modifier=Modifier,pw:Boolean=false,numeric:Boolean=false,onChange:(String)->Unit){
    OutlinedTextField(value,onChange,m.fillMaxWidth(),label={Text(label,fontSize=13.sp)},singleLine=true,
        shape=RoundedCornerShape(12.dp),visualTransformation=if(pw)PasswordVisualTransformation() else VisualTransformation.None,
        keyboardOptions=KeyboardOptions(keyboardType=when{pw->KeyboardType.Password;numeric->KeyboardType.Decimal;else->KeyboardType.Text}))
}
@Composable private fun Header(c:Control,wide:Boolean,orient:()->Unit){
    Line(Modifier.padding(horizontal=12.dp,vertical=6.dp)){
        Column(Modifier.weight(1f).clickable{c.sidebar=false;c.page=3}){
            Txt("Dummy Control",bright,if(wide)16 else 18,true)
            Txt(if(c.ready)c.wire!!.label else if(c.wire!=null)"连接中…" else "○  本地预览   ·   连接设备",if(c.ready)mint else muted,11)
        }
        if(wide)Txt(if(c.live)"● 实时" else "预览",
            if(c.live)mint else muted,12)
        Chip(if(wide)"竖屏" else "横屏",col=muted,click=orient)
        Chip("停止",Modifier.width(86.dp),red,true,Icons.Default.Close,44){c.stop()}
    }
}
@Composable private fun Nav(c:Control,wide:Boolean){
    val labels=listOf("控制","示教","终端","设备")
    val icons=listOf(Icons.Default.PlayArrow,Icons.AutoMirrored.Filled.List,Icons.Default.Build,Icons.Default.Settings)
    val order=labels.indices
    @Composable fun item(i:Int,m:Modifier){
        val col=if(c.page==i)mint else muted
        Column(m.clip(shape).background(if(c.page==i)tile else Color.Transparent).clickable{
            c.finishDrag();c.page=i
        },horizontalAlignment=Alignment.CenterHorizontally,verticalArrangement=Arrangement.Center){
            Icon(icons[i],labels[i],Modifier.size(21.dp),tint=col)
            Txt(labels[i],col,11,true)
        }
    }
    if(wide)Column(Modifier.width(57.dp).fillMaxHeight().padding(4.dp)){
        for(i in order)item(i,Modifier.fillMaxWidth().weight(1f))
    }else Row(Modifier.fillMaxWidth().height(64.dp).padding(horizontal=12.dp,vertical=5.dp)){
        for(i in order)item(i,Modifier.fillMaxHeight().weight(1f))
    }
}
@Composable fun Model(c:Control,m:Modifier,panelOpen:Boolean=false){
    Box(m.clip(RoundedCornerShape(18.dp)).background(panel)){
        AndroidView(factory={Viewport(it,c)},modifier=Modifier.fillMaxSize(),update={it.refresh(c.mode,c.axis,c.showRing,c.refProfile)})
        Column(Modifier.align(Alignment.TopStart).padding(10.dp)){
            Row(verticalAlignment=Alignment.CenterVertically,horizontalArrangement=Arrangement.spacedBy(9.dp)){
                Txt(if(c.live)"● 实测" else "◇ 预览",if(c.live)mint else violet,12,true)
                RenderRate(c)
            }
            if(LocalConfiguration.current.orientation==Configuration.ORIENTATION_LANDSCAPE)Txt("速度 "+c.speed,mint,12,true)
            Coordinates(c)
            if(c.feedbackSlow)Txt("反馈慢 · 暂停发目标",amber,12,true)
        }
        Column(Modifier.align(Alignment.TopEnd).padding(8.dp),verticalArrangement=Arrangement.spacedBy(5.dp)){
            Chip("关节",col=mint,height=36){c.sidebar=true}
            var menu by remember{mutableStateOf(false)}
            Chip("视角",height=34){menu=!menu}
            if(!menu&&c.page==0)Chip("清除轨迹",col=muted,height=34){c.clearTrail();c.say("轨迹已清除")}
            if(menu)listOf("复位","正视","侧视","俯视").forEachIndexed{i,s->
                Chip(s,height=31){c.cameraAt(i);menu=false}
            }
        }
        Column(Modifier.align(Alignment.BottomEnd).padding(end=if(panelOpen)340.dp else 9.dp,bottom=9.dp),horizontalAlignment=Alignment.End){
            TargetStatus(c)
            if(c.live)FeedbackRate(c)
            if(c.recording)Txt("● 录制中",red,12)
        }
        RecoverButton(c,Modifier.align(Alignment.BottomCenter).padding(end=if(panelOpen)330.dp else 0.dp,bottom=34.dp))
    }
}
// Frequently changing values live in small restartable scopes, separate from the GL view.
@Composable private fun RenderRate(c:Control){
    Txt("${c.fps} FPS",muted,11,true,true)
}
@Composable private fun Coordinates(c:Control){
    val p=Robot.forward(c.q,c.refProfile).tip
    Txt("X "+p.x.f(1)+"\nY "+p.y.f(1)+"\nZ "+p.z.f(1),muted,11,mono=true)
}
@Composable private fun TargetStatus(c:Control){
    val i=c.selected
    val ms=c.remainingMs
    if(ms>=0)Txt(if(ms==0L)c.waitingFor.ifEmpty{"等待到位"} else "预计剩余 "+(ms/1000.0).coerceAtLeast(.1).f(1)+" s",violet,12,true)
    if(c.mode!=0||c.highlight)Txt(if(c.mode==0)"J"+(i+1)+"   "+c.q[i].f()+"°" else "XYZ"[c.axis]+if(c.mode==1)" 平移" else " 旋转",
        if(c.mode==0&&c.locks.mask.has(i))amber else mint,15,true,mono=true)
}
@Composable private fun FeedbackRate(c:Control){
    Txt("反馈 ${c.latency} ms · ${c.hz} Hz",if(c.feedbackSlow)amber else muted,11,mono=true)
}
@Composable private fun RecoverButton(c:Control,m:Modifier){
    if(!Robot.inRange(c.q)&&!c.running)Chip("回到限位",m,amber,true){c.recover()}
}
@Composable fun Speed(c:Control){
    Line{
        Txt("速度",muted,13)
        Chip("−",Modifier.width(35.dp),height=34){c.speed=(c.speed-1).coerceAtLeast(1)}
        Slider(c.speed.toFloat(),{c.speed=it.toInt()},Modifier.weight(1f),valueRange=1f..100f)
        Chip("+",Modifier.width(35.dp),height=34){c.speed=(c.speed+1).coerceAtMost(100)}
        Txt(c.speed.toString().padStart(3),mint,16,true,true)
    }
}
@Composable private fun Controls(c:Control,m:Modifier){
    Column(m.background(panel,shape).verticalScroll(rememberScrollState()).padding(horizontal=12.dp,vertical=7.dp),
        verticalArrangement=Arrangement.spacedBy(5.dp)){
        Line{
            listOf("关节联动","末端 XYZ","末端旋转").forEachIndexed{i,s->
                Chip(s,Modifier.weight(1f),mint,c.mode==i,height=36){c.finishDrag();c.mode=i}
            }
        }
        if(c.mode!=0)Line{
            for(i in 0..2)Chip("XYZ"[i].toString(),Modifier.weight(1f),listOf(red,mint,violet)[i],c.axis==i,height=34){c.axis=i}
        }
        Speed(c)
        Line{
            Txt("实时反馈",if(c.live)mint else bright,13,true)
            Switch(c.live||c.syncing,{c.toggle()})
            Spacer(Modifier.weight(1f))
            Chip("使能",col=mint,height=36){c.enable()}
            Chip("失能",col=amber,height=36){c.disable()}
        }
        Line{
            Txt("回位时 J6",muted,13,true,m=Modifier.weight(1f))
            Chip("回到 0°",Modifier.weight(1f),mint,!c.holdPresetWrist,height=34){c.setPresetHold(false)}
            Chip("保持当前",Modifier.weight(1f),amber,c.holdPresetWrist,height=34){c.setPresetHold(true)}
        }
        Line{
            Chip(if(c.command)"命令模式" else "关节目标",Modifier.weight(1.2f),violet,height=37){
                c.command=!c.command
                c.say(if(c.command)"Home 和休息使用可中断六轴指令，速度固定为 10" else "Home 和休息使用当前设定速度")
            }
            Chip("Home",Modifier.weight(1f),height=37){c.preset(true)}
            Chip("休息",Modifier.weight(1f),height=37){c.preset(false)}
            Chip("同步",Modifier.weight(.92f),height=37){c.sync()}
        }
    }
}
@Composable fun ControlPage(c:Control,wide:Boolean,tools:Boolean){
    val m=Modifier.fillMaxSize().padding(horizontal=10.dp,vertical=3.dp)
    if(wide)Box(Modifier.fillMaxSize().padding(end=5.dp,top=3.dp,bottom=3.dp)){
        Model(c,Modifier.fillMaxSize(),panelOpen=tools)
        if(tools)Controls(c,Modifier.align(Alignment.CenterEnd).width(330.dp).fillMaxHeight())
    }else Column(m,verticalArrangement=Arrangement.spacedBy(8.dp)){
        Model(c,Modifier.fillMaxWidth().weight(1f))
        Controls(c,Modifier.fillMaxWidth().heightIn(max=(LocalConfiguration.current.screenHeightDp*.39f).dp))
    }
}
@Composable private fun Sidebar(c:Control){
    // Removing the drawer can cancel the gesture before onDragEnd is dispatched.
    DisposableEffect(c){onDispose{c.finishDrag()}}
    var custom by remember(c.wire,c.independentSpeed){mutableStateOf(false)}
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal=12.dp,vertical=10.dp),
        verticalArrangement=Arrangement.spacedBy(5.dp)){
        Line{
            Txt("关节控制",bright,19,true,m=Modifier.weight(1f))
            if(c.independentSpeed)Chip(if(custom)"滑杆" else "独立速度",col=mint,height=36){custom=!custom}
            Chip("关闭",height=36){c.sidebar=false}
        }
        Speed(c)
        if(custom){IndependentTarget(c);return@Column}
        for(i in 0..5)JointRow(c,i)
        val selected=c.selected
        var raw by remember(selected){mutableStateOf("")}
        Line{
            Field("J${selected+1}  输入角度 °",raw,Modifier.weight(1f)){raw=it}
            Chip("执行",col=mint){
                raw.toDoubleOrNull()?.let{c.exact(selected,it)}?:c.say("请输入有效角度")
            }
        }
        Txt("点右侧角度选轴。双击臂段锁住两端，单独解锁仅释放该轴。",muted,12)
    }
}
@Composable private fun IndependentTarget(c:Control){
    var positions by remember(c.live){mutableStateOf(c.q.map{it.f()})}
    var settings by remember(c.live){mutableStateOf(List(6){c.speed.toString()})}
    var mask by remember(c.live){mutableIntStateOf(0)}
    Txt("勾选轴使用独立速度，其他轴使用全局速度。各轴可能先后到达，中间路径随之改变。仅对本页六轴目标生效。",amber,12)
    for(i in 0..5){
        Line{
            Field("J"+(i+1)+" 目标 °",positions[i],Modifier.weight(1.2f)){
                positions=positions.toMutableList().also{p->p[i]=it}
            }
            Field("速度",settings[i],Modifier.weight(1f),numeric=true){
                settings=settings.toMutableList().also{p->p[i]=it}
            }
            Checkbox(mask.has(i),{mask=mask xor (1 shl i)})
        }
    }
    Line{
        Chip("填入当前",Modifier.weight(1f)){positions=c.q.map{it.f()}}
        Chip(if(c.live)"发送六轴目标" else "模拟六轴目标",Modifier.weight(1.4f),if(c.live)amber else mint,true){
            val q=positions.map{it.toDoubleOrNull()?:Double.NaN}
            val speeds=if(mask==0)null else settings.indices.map{if(mask.has(it))settings[it].toIntOrNull()?:0 else c.speed}
            c.jointTarget(q,speeds)
        }
    }
    Txt(if(mask==0)"未勾选时使用原同步指令。" else "速度 1–100，J6 直驱最高 18°/s。",muted,12)
}
@Composable private fun JointRow(c:Control,i:Int){
    val locked=c.locks.mask.has(i)
    val selected=c.highlight&&i==c.selected
    val accent=if(locked)amber else mint
    val span=Robot.hi[i]-Robot.lo[i]
    val low=remember(i,c.refProfile){Robot.lo[i].f(0)+"°"}
    val high=remember(i,c.refProfile){Robot.hi[i].f(0)+"°"}
    Line(Modifier.background(if(selected)tile else ink,shape).padding(horizontal=9.dp,vertical=3.dp)){
        Box(Modifier.weight(1f).height(54.dp).pointerInput(i,locked,span){
            if(!locked)detectHorizontalDragGestures(
                onDragStart={c.selectJoint(i);c.beginDrag()},
                onDragEnd=c::finishDrag,onDragCancel=c::finishDrag
            ){change,dx->
                change.consume()
                c.drag(dx*span/(size.width-20.dp.toPx()).coerceAtLeast(1f),i,0)
            }
        }){
            Canvas(Modifier.fillMaxWidth().height(38.dp)){
                val pad=10.dp.toPx()
                val start=Offset(pad,center.y)
                val end=Offset(size.width-pad,center.y)
                fun pos(q:Q):Offset{
                    val f=((q[i]-Robot.lo[i])/span).coerceIn(0.0,1.0).toFloat()
                    return Offset(pad+f*(size.width-2*pad),center.y)
                }
                val thumb=pos(c.q)
                drawLine(muted.copy(alpha=.32f),start,end,4.dp.toPx())
                drawLine(accent,start,thumb,4.dp.toPx())
                if(c.live&&c.showGoal)c.goal?.let{drawCircle(violet,5.dp.toPx(),pos(it))}
                drawCircle(accent,9.dp.toPx(),thumb)
                drawCircle(ink,3.dp.toPx(),thumb)
            }
            Txt(low,muted,11,m=Modifier.align(Alignment.BottomStart))
            Txt(high,muted,11,m=Modifier.align(Alignment.BottomEnd))
        }
        Column(Modifier.widthIn(min=94.dp).clickable{c.selectJoint(i)},horizontalAlignment=Alignment.End){
            val angle=c.q[i].f()
            Txt("J${i+1}  ${angle}°",if(locked||selected)accent else bright,13,true,true,Modifier.padding(vertical=2.dp))
            Chip(if(locked)"解锁" else "锁定",Modifier.width(80.dp),if(locked)amber else muted,
                icon=Icons.Default.Lock,height=32){c.lock(i,false)}
        }
    }
}
