package io.github.lvyc1234.dummy

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts.OpenDocument
import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalView

@Composable internal fun RefFirmwarePanel(c:Control) {
    val file=rememberLauncherForActivityResult(OpenDocument()){it?.let(c::selectRef)}
    val status=c.refInfo
    val otg=c.wire is Cable
    var safe by remember(c.wire,c.updating,c.refVersionLabel,status){mutableStateOf(false)}
    val view=LocalView.current
    DisposableEffect(c.refBusy,view) {
        val maintaining=c.refBusy
        val previous=view.keepScreenOn
        if(maintaining)view.keepScreenOn=true
        onDispose{if(maintaining)view.keepScreenOn=previous}
    }
    Block {
        Line {
            Txt("STM32 主控固件",bright,17,true,m=Modifier.weight(1f))
            if(!c.updating)Chip(if(status==null)"读取版本" else "刷新",col=mint){c.refreshRef()}
        }
        Txt("F405RG   /   "+if(otg)"USB OTG · CDC" else "Wi-Fi · ESP32 转发",muted,13)
        if(status!=null) {
            val state=when(status.state) {
                "idle"->"已验证"
                "boot"->"引导维护"
                "checking"->"正在自检"
                "upload"->"正在写入"
                else->"恢复模式"
            }
            Txt(status.slot+" 槽   ·   "+status.version+"   ·   "+state,mint,15,true)
            if(status.reason==1)Txt("试启动未通过，已自动回退。",amber,13,true)
            if(status.reason==2)Txt("上次启动为手动回退。",muted,13)
        }
        if(c.refBusy) {
            LinearProgressIndicator(progress={c.progress/100f},modifier=Modifier.fillMaxWidth(),color=mint)
            Txt("维护期间禁止运动和示教。保持前台、供电与连接。",amber,13)
            if(c.refPermission)Txt("主控重新连接，请允许本次 USB 访问。",bright,14,true)
            if(!c.refCommitted)OutlinedButton(onClick=c::cancelRef,modifier=Modifier.fillMaxWidth()){Text("取消维护")}
        } else if(status==null) {
            Txt("首次使用须先通过 ST-Link 安装 REF1 引导程序及应用。此处仅更新主控应用。",muted,13)
        } else if(status.canInstall&&!c.updating) {
            Txt("选择已签名的双槽 .bin。升级将覆盖 "+status.inactive+" 槽，旧的回退版本会被替换。",muted,13)
            if(otg)Txt("重启时可能多次请求 USB 授权，请始终连接同一块主板。",muted,13)
            Chip("选择主控升级包",Modifier.fillMaxWidth(),mint){
                if(c.canRef)file.launch(arrayOf("*/*")) else c.say("请停止操作，关闭实时反馈")
            }
            Line {
                Checkbox(safe,{safe=it})
                Txt("已停稳、有支撑、无负载、已失能，电机动力已隔离，且无人同时操作",bright,13,m=Modifier.weight(1f))
            }
            val enabled=c.canRef&&safe
            Button(onClick={c.installRef(false,safe);safe=false},enabled=enabled&&c.refVersionLabel!=null,
                modifier=Modifier.fillMaxWidth()){Text("升级并重启主控 "+c.refVersionLabel.orEmpty())}
            OutlinedButton(onClick={c.installRef(true,safe);safe=false},enabled=enabled&&status.canRollback,
                modifier=Modifier.fillMaxWidth()){
                Text(if(status.canRollback)"回退至 "+status.previous else "暂无可回退版本")
            }
        } else if(!status.canInstall)Txt("请等待本次主控维护结束后刷新。",amber,13)
        if(c.refText.isNotEmpty())Txt(c.refText,amber,13,true)
    }
}
