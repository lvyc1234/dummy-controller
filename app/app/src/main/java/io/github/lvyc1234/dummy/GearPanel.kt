package io.github.lvyc1234.dummy

import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import kotlin.math.abs

private fun Int.describeGear()="${abs(this)}∶1 "+if(this<0)"反向" else "正向"

@Composable internal fun GearPanel(c:Control){
    val link=c.gear
    val base=link.frame
    val editable=base?.writable==true&&c.canRef&&c.foreground
    var expanded by remember(c.wire){mutableStateOf(false)}
    Block{
        Line{
            Txt("电机减速比与方向",bright,17,true,m=Modifier.weight(1f))
            if(!link.busy)Chip(if(base==null)"读取" else "刷新",col=mint,click=c::refreshGears)
        }
        if(link.message.isNotEmpty())Txt(link.message,
            if(link.busy)muted else if(base!=null)mint else amber,13)
        if(base==null){
            if(!link.busy)Txt("主控 1.0.21 起支持逐轴配置。Wi-Fi 连接还需无线桥 4.2.13 或以上。",muted,12)
            return@Block
        }
        val unset=base.revision==0L
        val label=when{
            base.state==GearState.FAULT->"配置存储异常"
            base.state==GearState.REBOOT->"已保存 · 待重启"
            unset->"预填值 · 尚未生效"
            else->"当前生效 · #${base.revision}"
        }
        if(base.state==GearState.FAULT){
            Txt("主控配置存储异常，已禁止写入和使能。请核对主控状态。",red,13,true)
            return@Block
        }
        Line{
            Txt(label,if(base.active)mint else amber,13,true,m=Modifier.weight(1f))
            Txt("J6  "+base.gears.signed[5].describeGear(),bright,14,true)
        }
        if(base.state==GearState.REBOOT)Txt("保持支撑与动力隔离，手动重启主控，再连接并重新读取。核对角度、方向与零位后再考虑使能。",amber,13,true)
        if(unset)Txt("按实物修改再保存。J6 裸轴直驱应填 1，实际装有 30∶1 减速器才填 30。未确认前禁止使能。",amber,13,true)
        if(base.state==GearState.BUSY)Txt("当前只读。可靠支撑、关闭实时反馈并隔离电机动力。如已使能或有反馈，在「控制」页点一次「失能」，再回「设备」页点「刷新」。",amber,13)
        if(!link.busy){
            Chip(when{expanded->"收起六轴";editable->"核对并编辑六轴";else->"查看六轴"},
                Modifier.fillMaxWidth(),mint){expanded=!expanded}
            if(expanded)key(c.wire,link.serial,editable){GearEditor(c,base,editable)}
        }
    }
}

@Composable private fun GearEditor(c:Control,base:GearFrame,editable:Boolean){
    val axes=base.gears.signed
    if(!editable){
        for(i in axes.indices)Line{
            Txt("J${i+1}",muted,14,true,m=Modifier.weight(1f))
            Txt(axes[i].describeGear(),bright,14,true)
        }
        if(base.writable)Txt("请结束其他操作，再编辑传动参数。",amber,13)
        return
    }
    var values by remember{mutableStateOf(axes.map{abs(it).toString()})}
    var reverse by remember{mutableStateOf(axes.map{it<0})}
    val target=Gears.fromFields(values,reverse)
    var isolated by remember(values,reverse){mutableStateOf(false)}
    var checked by remember(values,reverse){mutableStateOf(false)}
    Txt("输出轴转一圈时电机所转圈数，填 1–100 的整数。正向表示关节正转对应电机正转，反向表示相反。",muted,12)
    for(i in axes.indices)Line{
        Txt("J${i+1}",bright,14,true)
        Field("减速比",values[i],Modifier.weight(1f),numeric=true){s->
            values=values.mapIndexed{j,old->if(j==i)s else old}
        }
        Txt("∶1",muted,13)
        for(back in listOf(false,true)){
            Chip(if(back)"反向" else "正向",height=40,col=if(back)violet else mint,active=reverse[i]==back){
                reverse=reverse.mapIndexed{j,old->if(j==i)back else old}
            }
        }
    }
    if(target==null){Txt("六个减速比都需填写 1 到 100 的整数。",amber,13);return}
    val changes=axes.indices.filter{target.signed[it]!=axes[it]}
    if(changes.isEmpty()&&base.state!=GearState.UNSET){Txt("与主控一致，无需保存。",muted,13);return}
    if(changes.isNotEmpty())Txt(changes.joinToString("\n"){
        "J${it+1}   ${axes[it].describeGear()} → ${target.signed[it].describeGear()}"
    },bright,13,true)
    if(target!=Gears.original)Txt("当前传动组合不支持旧版裸轴专用校准。",amber,12)
    Txt("裸轴直驱只能填 1。传动参数填错可能造成大幅运动或反向运动。保存后需手动重启主控。",amber,13,true)
    Line{
        Checkbox(isolated,{isolated=it})
        Txt("已可靠支撑、失能、隔离电机动力，无人同时操作。",bright,13,m=Modifier.weight(1f))
    }
    Line{
        Checkbox(checked,{checked=it})
        Txt("已逐轴核对传动比和方向。J6 实物为 ${target.signed[5].describeGear()}。",bright,13,m=Modifier.weight(1f))
    }
    Button(onClick={
        c.saveGears(base,target,isolated&&checked)
        isolated=false;checked=false
    },enabled=isolated&&checked&&c.canRef,modifier=Modifier.fillMaxWidth()){
        Text("保存六轴配置并回读")
    }
}
