package io.github.lvyc1234.dummy

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts.OpenDocument
import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.delay

@Composable fun FirmwarePanel(c:Control){
    val file=rememberLauncherForActivityResult(OpenDocument()){it?.let(c::selectFirmware)}
    var safe by remember(c.wire,c.updating,c.targetVersion){mutableStateOf(false)}
    var ssid by remember(c.wire){mutableStateOf("")}
    var password by remember(c.wire){mutableStateOf("")}
    var wifi by remember{mutableStateOf(false)}
    LaunchedEffect(c.wire){c.refreshBridge()}
    Block{
        Line{
            Txt("ESP32 固件管理",bright,17,true,m=Modifier.weight(1f))
            if(!c.updating)Chip("刷新",col=mint){c.refreshBridge()}
        }
        val info=c.bridge
        if(info!=null){
            if(info.rolledBack)Txt("上次试启动未通过，已自动回滚。",amber,13,true)
            Txt("ESP32   /   "+info.version+"   ·   "+info.slot+"   ·   "+if(info.valid)"已验证" else "待验证",mint,14,true)
            Txt("Flash  "+info.flash/1024+" KiB    单槽  "+info.capacity/1024+" KiB",muted,13)
            Txt("内存  "+info.free/1024+" / "+info.heap/1024+" KiB 可用    最低  "+info.minimum/1024+" KiB",muted,13)
            if(c.trialUntil!=0L){
                var left by remember{mutableIntStateOf(info.trial)}
                LaunchedEffect(c.trialUntil){
                    do{left=((c.trialUntil-now()+999)/1000).toInt().coerceAtLeast(0);delay(500)}while(left>0)
                }
                Txt("正在试用新 Wi-Fi · 剩余 "+left+" 秒",amber,15,true)
                Txt("核对当前网络后再确认。超时或断电自动恢复原网络。",muted,13)
                if(!c.updating)Line{
                    Chip("确认替换",Modifier.weight(1f),mint,true){c.maintain("wifi/confirm")}
                    Chip("恢复原网络",Modifier.weight(1f),amber){c.maintain("wifi/cancel")}
                }
            }else if(c.updating){
                LinearProgressIndicator(progress={c.progress/100f},modifier=Modifier.fillMaxWidth(),color=mint)
                Txt("维护中，禁止运动与示教"+if(c.progress>0)" · 上传 "+c.progress+"%" else "",amber,13)
            }else{
                Line{
                    Chip("本地升级",Modifier.weight(1f),mint,!wifi){wifi=false;safe=false}
                    Chip("更换 Wi-Fi",Modifier.weight(1f),mint,wifi){wifi=true;safe=false}
                }
                if(wifi){
                    Field("2.4 GHz 网络名称",ssid){ssid=it}
                    Field("Wi-Fi 密码",password,pw=true){password=it}
                    Txt("请在 3 分钟内连接新网络、重新登录并点击确认替换。超时或断电会恢复原网络。固定地址需兼容新网段。",amber,13)
                }else{
                    Txt("只接受签名的 OTA .bin。写入会覆盖备用槽，期间请保持应用前台、网络和供电。",muted,13)
                    Chip("选择本地 .bin",Modifier.fillMaxWidth(),mint){if(c.canMaintain)file.launch(arrayOf("*/*")) else c.say("请先停止操作并退出实时反馈")}
                }
                Line{
                    Checkbox(safe,{safe=it})
                    Txt("已确认停稳、有支撑、无负载，动力已隔离，其他控制端已停止",bright,13,m=Modifier.weight(1f))
                }
                if(!c.canMaintain)Txt("请先结束操作并关闭实时反馈。",amber,12)
                val enabled=safe&&c.canMaintain&&info.valid&&info.state=="idle"
                if(wifi){
                    Button(enabled=enabled,onClick={c.maintain("wifi/try",safe,ssid,password);password="";safe=false},modifier=Modifier.fillMaxWidth()){Text("试用新网络")}
                }else{
                    Button(enabled=enabled&&c.targetVersion!=null,onClick={c.maintain("ota/finish",safe);safe=false},modifier=Modifier.fillMaxWidth()){Text("升级并重启 "+c.targetVersion.orEmpty())}
                    OutlinedButton(enabled=enabled&&info.previous.isNotEmpty(),onClick={c.maintain("ota/rollback",safe);safe=false},modifier=Modifier.fillMaxWidth()){
                        Text(if(info.previous.isEmpty())"暂无可回退版本" else "回退至 "+info.previous)
                    }
                }
            }
        }
        if(c.serviceText.isNotEmpty())Txt(c.serviceText,amber,13,true)
    }
}
