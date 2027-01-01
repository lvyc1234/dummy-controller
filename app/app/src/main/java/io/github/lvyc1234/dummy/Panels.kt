package io.github.lvyc1234.dummy

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts.*
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.*
import androidx.compose.foundation.selection.toggleable
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.*
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.*
import kotlinx.coroutines.*

@Composable fun Teach(c:Control,wide:Boolean){
    val save=rememberLauncherForActivityResult(CreateDocument("application/json")){it?.let{u->c.transfer(u,true)}}
    val load=rememberLauncherForActivityResult(OpenDocument()){it?.let{u->c.transfer(u,false)}}
    val p=c.active
    var selected by remember(c.index,p.name){mutableIntStateOf(-1)}
    var name by remember(c.index,p.name){mutableStateOf(p.name)}
    var remove by remember(c.index,p.name){mutableStateOf(false)}
    @Composable fun details(m:Modifier){
        LazyColumn(m,verticalArrangement=Arrangement.spacedBy(9.dp)){
            item{
                Block{
                    Line{
                        Txt(if(c.running)"执行中 · "+(c.cursor+1) else "示教编程",bright,17,true,m=Modifier.weight(1f))
                        Txt(if(c.live)"真机" else "预览",if(c.live)amber else violet,13,true)
                        Chip("新建",col=mint){c.create()}
                    }
                    Row(Modifier.horizontalScroll(rememberScrollState()),horizontalArrangement=Arrangement.spacedBy(7.dp)){
                        c.programs.forEachIndexed{i,a->Chip(a.name,col=mint,active=c.index==i,height=34){c.select(i)}}
                    }
                    Line{
                        Chip("记点",Modifier.weight(1f),mint){c.add()}
                        Chip(if(c.recording)"结束录制" else "连续录制",Modifier.weight(1.35f),red,c.recording){c.record(!c.recording)}
                        Chip(if(c.live)"执行" else "模拟",Modifier.weight(1f),mint,true){c.play()}
                        Chip("循环",Modifier.weight(1f),violet,c.cycle){if(!c.running)c.cycle=!c.cycle}
                    }
                    Line(Modifier.toggleable(c.waitForFeedback,enabled=!c.running,role=Role.Switch){
                        c.waitForFeedback=it
                    }){
                        Column(Modifier.weight(1f)){
                            Txt("逐点等待到位反馈",bright,14,true)
                            Txt(if(c.waitForFeedback)"每一点确认到位后再发下一点" else "零停留点连续执行，停留点和终点确认到位",muted,12)
                        }
                        Switch(c.waitForFeedback,null,enabled=!c.running)
                    }
                    Txt(p.steps.size.toString()+" 个点位   ·   速度 "+c.speed+"   ·   "+if(c.recording)"切至控制页拖动以记录" else "点选行编辑或排序",muted,12)
                    if(p.archived)Txt("旧版轨迹只供查看和导出，不能作为普通示教程序执行。",amber,12)
                }
            }
            itemsIndexed(p.steps){i,pt->
                Block(Modifier.clickable{selected=if(selected==i)-1 else i}){
                    Line{
                        Txt((i+1).toString().padStart(2,'0'),if(i==c.cursor)amber else mint,15,true,true)
                        Column(Modifier.weight(1f)){
                            Txt("速度 ${pt.speed}   ·   停留 ${pt.waitMs} ms",muted,13)
                            if(pt.travelMs>0)Txt("录制间隔 ${pt.travelMs} ms",muted,11)
                        }
                        Chip("到这个点",col=if(c.live)amber else mint,height=38){c.play(i)}
                    }
                    Txt(pt.q.joinToString("  "){it.f(1)+"°"},bright,12,mono=true)
                    if(selected==i){
                        var v by remember(pt){mutableStateOf(pt.speed.toString())}
                        var delay by remember(pt){mutableStateOf(pt.waitMs.toString())}
                        fun revise(retime:IntRange=IntRange.EMPTY,f:MutableList<Point>.()->Unit){
                            if(c.recording||c.running)return
                            val changed=p.steps.toMutableList().apply(f)
                            // A recorded interval belongs to one pair of consecutive poses.
                            for(k in retime)if(k in changed.indices)changed[k]=changed[k].copy(travelMs=0)
                            c.edit(changed)
                        }
                        Line{
                            Field("速度",v,Modifier.weight(1f),numeric=true){v=it}
                            Field("停留 ms",delay,Modifier.weight(1.3f),numeric=true){delay=it}
                            Chip("保存",col=mint){
                                val a=v.toIntOrNull();val b=delay.toIntOrNull()
                                if(a!=null&&b!=null&&a in 1..100&&b in 0..600000)revise{
                                    set(i,pt.copy(speed=a,waitMs=b,travelMs=if(a==pt.speed)pt.travelMs else 0))
                                }
                                else c.say("速度 1–100，停留 0–600000 ms")
                            }
                        }
                        Line{
                            Chip("上移",Modifier.weight(1f)){if(i>0)revise(i-1..i+1){add(i-1,removeAt(i));selected--}}
                            Chip("下移",Modifier.weight(1f)){if(i<p.steps.lastIndex)revise(i..i+2){add(i+1,removeAt(i));selected++}}
                            Chip("用当前值",Modifier.weight(1.4f)){
                                if(Robot.inRange(c.q))revise(i..i+1){set(i,pt.copy(q=c.q.fit()))}else c.say("位置超限")
                            }
                            Chip("移除",Modifier.weight(1f),red){revise(i..i){removeAt(i);selected=-1}}
                        }
                    }
                }
            }
            item{
                Block{
                    Line{
                        Field("程序名称",name,Modifier.weight(1f)){name=it}
                        Chip("重命名"){c.edit(name=name)}
                    }
                    Line{
                        Chip("导入",Modifier.weight(1f)){if(!c.busy&&!c.recording)load.launch(arrayOf("application/json","text/plain","application/octet-stream"))}
                        Chip("导出",Modifier.weight(1f)){if(!c.busy)save.launch("DummyControl.json")}
                        Chip(if(remove)"确认删除" else "删除程序",Modifier.weight(1.2f),red){
                            if(remove){c.delete();remove=false}else remove=true
                        }
                    }
                    Txt("紫色折线连接示教点，青色为实测或预览轨迹。连续执行时，零停留点附近可能平滑过渡。需要精确到点时，请开启逐点等待。停止按钮同时结束循环和录制。",muted,12)
                }
            }
        }
    }
    val mod=Modifier.fillMaxSize().padding(horizontal=10.dp,vertical=4.dp)
    if(wide)Row(mod,horizontalArrangement=Arrangement.spacedBy(8.dp)){
        Model(c,Modifier.weight(1f).fillMaxHeight());details(Modifier.weight(1.1f))
    }else Column(mod,verticalArrangement=Arrangement.spacedBy(8.dp)){
        Model(c,Modifier.fillMaxWidth().fillMaxHeight(.36f));details(Modifier.weight(1f))
    }
}
private const val HOME_OFFSET="dummy0.robot.joint_all.apply_home_offset()"
@Composable fun Terminal(c:Control){
    var input by remember{mutableStateOf("#GETJPOS")}
    var maintenance by remember(c.wire,c.canCalibrate){mutableStateOf(false)}
    fun requestOffset(){
        if(c.canCalibrate)maintenance=true
        else c.say(when{
            c.wire !is Cable->"写入零位仅支持主控 USB OTG"
            !c.gear.reference->"当前传动配置不支持原生 USB 零位写入"
            else->"请先停止操作、关闭实时反馈并确认失能"
        })
    }
    LazyColumn(Modifier.fillMaxSize().padding(horizontal=13.dp),verticalArrangement=Arrangement.spacedBy(7.dp)){
        item{Block{
            Line{
                Txt("通信终端",bright,18,true,m=Modifier.weight(1f))
                Txt(if(c.live)"● 实时" else "◇ 预览",if(c.live)mint else violet)
                Chip("清空"){c.log.clear()}
            }
            Txt("运动命令遵循实时开关和锁定。使能、失能、软件停止直接作用于已连接设备。",amber,12)
            Txt("!HOME 和 !RESET 固定速度 10，J6 始终回到 0°。保持选项只用于控制页按钮。",muted,12)
            Row(Modifier.horizontalScroll(rememberScrollState()),horizontalArrangement=Arrangement.spacedBy(6.dp)){
                listOf("#GETJPOS","?status","?ping","!HOME","!RESET","!START","!DISABLE","!STOP","& 六轴").forEach{
                    Chip(it,height=34){input=if(it.startsWith("&"))Robot.packet(c.q.fit(),c.speed) else it}
                }
            }
            Line{
                Field("单行命令",input,Modifier.weight(1f)){input=it}
                Chip("发送",col=mint,active=true){
                    if(input.trim()==HOME_OFFSET)requestOffset()
                    else {maintenance=false;c.terminal(input)}
                }
            }
            HorizontalDivider(color=tile)
            Line{
                Txt("USB OTG 专用",muted,12,m=Modifier.weight(1f))
                Chip("写入六轴零位",col=if(c.canCalibrate)amber else muted,height=38){requestOffset()}
            }
            Txt(HOME_OFFSET,muted,11,mono=true,m=Modifier.horizontalScroll(rememberScrollState()))
            if(maintenance&&c.canCalibrate)OffsetReview(c){maintenance=false}
            Txt("最近 180 条记录 · 自动轮询省略",muted,12)
        }}
        items(c.log){s->Txt(s,if(s.startsWith("↑"))mint else muted,12,mono=true,m=Modifier.padding(4.dp))}
    }
}
@Composable private fun OffsetReview(c:Control,close:()->Unit){
    var checked by remember{mutableStateOf(false)}
    Column(Modifier.fillMaxWidth().background(ink,shape).padding(12.dp),verticalArrangement=Arrangement.spacedBy(7.dp)){
        Txt("将当前位置永久写入六轴零位",amber,15,true)
        Txt("此操作会改写校准数据。请按机械零位对齐六轴，固定好机械臂，确认静止、无负载、动力已隔离，保持主控逻辑供电和驱动通信。",bright,13)
        Line(Modifier.toggleable(checked,role=Role.Checkbox){checked=it}){
            Checkbox(checked,null)
            Txt("已核对机械零位和支撑，现场无人操作",amber,13,m=Modifier.weight(1f))
        }
        Line{
            Chip("取消",Modifier.weight(1f),click=close)
            Button(onClick={
                if(checked&&c.canCalibrate){
                    checked=false
                    close()
                    c.applyHomeOffset()
                }
            },modifier=Modifier.weight(1.6f),enabled=checked&&c.canCalibrate,
                colors=ButtonDefaults.buttonColors(containerColor=red,contentColor=ink),
                contentPadding=PaddingValues(horizontal=6.dp),shape=shape){
                Text("确认写入零位",fontSize=13.sp)
            }
        }
    }
}
@OptIn(ExperimentalFoundationApi::class)
@Composable private fun NetworkAddress(value:String,c:Control,placeholder:String="未获取"){
    val clip=androidx.compose.ui.platform.LocalClipboardManager.current
    if(value.isEmpty()){Txt(placeholder,muted,13);return}
    fun copy(){
        clip.setText(androidx.compose.ui.text.AnnotatedString(value))
        c.say("地址已复制")
    }
    Txt(value,mint,14,mono=true,m=Modifier.fillMaxWidth().combinedClickable(
        onLongClickLabel="复制地址",onLongClick={copy()},onClickLabel="复制地址",onClick={copy()}
    ).padding(vertical=7.dp))
}

@Composable private fun PortEditor(c:Control,p:ExtraPorts){
    var editing by remember(c.wire,p){mutableStateOf(false)}
    Txt("固定端口　HTTP 80 → HTTPS / WSS 443",muted,13)
    fun state(on:Boolean,ready:Boolean)=if(ready)"已监听" else if(on)"监听失败" else "关闭"
    Txt("附加 HTTP  "+p.http+" · "+state(p.httpOn,p.httpReady),bright,13)
    Txt("附加 HTTPS / WSS  "+p.https+" · "+state(p.httpsOn,p.httpsReady),bright,13)
    if(!c.updating&&c.trialUntil==0L)Chip(if(editing)"取消修改" else "修改附加端口",col=mint){editing=!editing}
    if(!editing||c.updating||c.trialUntil!=0L)return
    var http by remember(p){mutableStateOf(p.http.toString())}
    var https by remember(p){mutableStateOf(p.https.toString())}
    var h by remember(p){mutableStateOf(p.httpOn)}
    var s by remember(p){mutableStateOf(p.httpsOn)}
    var safe by remember(h,s,http,https,c.canMaintain){mutableStateOf(false)}
    Toggle("附加 HTTP 跳转",h){h=it}
    Field("HTTP 端口",http,numeric=true){http=it}
    Toggle("附加 HTTPS / WSS",s){s=it}
    Field("HTTPS 端口",https,numeric=true){https=it}
    val next=p.copy(http=portNumber(http)?:0,https=portNumber(https)?:0,httpOn=h,httpsOn=s)
    val valid=runCatching{next.body()}.isSuccess
    if(!valid)Txt("填写两个不同的端口号，范围 1–65535，不能使用 80 或 443。",amber,13)
    Txt("IPv4 / IPv6 共用设置。附加 HTTP 跳转到 "+(if(s)https else "443")+"，保存后无线桥重启。",muted,13)
    Line{
        Checkbox(safe,{safe=it})
        Txt("已确认停稳、有支撑、无负载，动力已隔离，可中断控制",bright,13,m=Modifier.weight(1f))
    }
    Button(onClick={c.savePorts(next,safe);safe=false;editing=false},
        enabled=valid&&safe&&c.canMaintain&&c.bridge?.valid==true&&c.bridge?.state=="idle",
        modifier=Modifier.fillMaxWidth()){Text("保存端口并重启")}
}
@Composable fun Settings(c:Control){
    val scope=rememberCoroutineScope()
    var ip by remember{mutableStateOf("")}
    var user by remember{mutableStateOf("")}
    var pw by remember{mutableStateOf("")}
    var pin by remember{mutableStateOf("")}
    var checked by remember{mutableStateOf(false)}
    var rememberPw by remember{mutableStateOf(false)}
    val certificate=rememberLauncherForActivityResult(OpenDocument()){it?.let(c::pair)}
    var inspecting by remember{mutableStateOf(false)}
    var verifiedLegacy by remember{mutableStateOf<Pair<String,String>?>(null)}
    fun select(host:String){
        verifiedLegacy=null
        val normalized=endpoint(host)?.key?:host
        ip=normalized
        val d=c.devices.knownDevice(normalized)
        user=d?.user.orEmpty();pw=d?.let{c.store.password(it)}.orEmpty()
        rememberPw=pw.isNotEmpty();pin=d?.pin?:c.confirmed(normalized).orEmpty();checked=d!=null
    }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(12.dp),
        verticalArrangement=Arrangement.spacedBy(12.dp)){
        val w=c.wire
        if(w==null){
            if(c.serviceText.isNotEmpty())Txt(c.serviceText,amber,14,true)
            Block{
                Line{
                    Txt("连接机械臂",bright,17,true,m=Modifier.weight(1f))
                    Chip(if(c.scanning)"发现中…" else "局域网发现",col=mint){c.scan()}
                    Chip("USB OTG"){c.connect()}
                }
                Txt("登录成功会断开上一控制端。通过 mDNS 查找机械臂。也可输入 IPv4、IPv6 或域名，或导入公开证书。USB 请接主控 CDC 口。",muted,12)
                Line{
                    Chip("导入设备证书",col=muted){certificate.launch(arrayOf("*/*"))}
                    Txt(if(c.scanning)"正在查找…" else if(c.found.isNotEmpty())"发现 "+c.found.size+" 台" else "支持 .crt / .cer / .pem",muted,12)
                }
                (c.found+c.devices.map{it.ip}).forEach{host->
                    Line{
                        Chip((if(host in c.found)"●  " else "")+host,Modifier.weight(1f),mint){select(host)}
                        c.devices.firstOrNull{it.ip==host}?.let{d->
                            Chip("连接",col=mint,active=true){
                                select(host)
                                val value=pw;pw=""
                                c.quick(d,value)
                            }
                            Chip("忘记",col=red){c.forget(host);if(ip==host)select("")}
                        }
                    }
                }
                Line{
                    Field("IPv4、IPv6 或域名",ip,Modifier.weight(1f)){
                        ip=it.trim();pin="";checked=false;pw="";rememberPw=false;verifiedLegacy=null
                    }
                    Chip(if(inspecting)"读取中…" else "读指纹",col=mint){
                        val host=endpoint(ip)?.key
                        if(host==null)c.say("请输入合法 IPv4、IPv6 或 DNS 名称。链路本地 IPv6 请使用发现到的 .local 名称")
                        else if(!inspecting){
                            ip=host;inspecting=true;checked=false;pin="";pw="";verifiedLegacy=null
                            val saved=c.devices.knownDevice(host)?.pin.orEmpty()
                            scope.launch{
                                val r=withContext(Dispatchers.IO){runCatching{c.inspectHost(host,saved)}}
                                if(ip==host){
                                    pin=r.getOrDefault("")
                                    if(pin.isEmpty())c.say(if((r.exceptionOrNull() as? Notice)?.pinMismatch==true)
                                        "公钥已更改，请线下核实后忘记旧记录" else connectionError(r.exceptionOrNull()?:Exception(),endpoint(host)!!.port))
                                    else if(saved.isNotEmpty()&&saved!=pin)verifiedLegacy=saved to pin
                                }
                                inspecting=false
                            }
                        }
                    }
                }
                Txt("默认 HTTPS 443。自定义示例　[2001:db8::7]:7443 或 arm.local:7443",muted,12)
                val target=endpoint(ip)
                if(target!=null)Line{
                    for(port in listOf(443,7443))Chip("HTTPS $port",Modifier.weight(1f),mint,target.port==port){
                        select(target.copy(port=port).key)
                    }
                    if(pin.isEmpty()&&c.devices.knownDevice(ip)!=null)Chip("载入已保存"){select(ip)}
                }
                if(pin.isNotEmpty()){
                    val old=c.devices.knownDevice(ip)
                    Txt(if(old?.pin==pin)"已保存的 SHA-256 指纹（兼容旧证书）" else "设备公钥指纹 · SPKI SHA-256",muted,12)
                    Text(pin.uppercase().chunked(2).joinToString(" "),fontFamily=FontFamily.Monospace,color=mint,fontSize=12.sp)
                    if(old!=null&&old.pin!=pin&&verifiedLegacy!=(old.pin to pin)){
                        Txt("与原指纹不同，已阻止登录。请线下核实，更新证书后需先忘记旧设备。",red,13)
                    }else{
                        Line{
                            Checkbox(checked,{checked=it})
                            Txt("我已与可信资料核对完整指纹",bright,13)
                        }
                        if(checked){
                            Field("用户名",user){user=it}
                            Field("密码",pw,pw=true){pw=it}
                            Toggle("用 Android Keystore 保护并记住密码",rememberPw){rememberPw=it}
                            Chip("登录并连接",Modifier.fillMaxWidth(),mint,true,height=45){
                                c.connect(Device(ip,pin,user),pw,rememberPw);pw=""
                            }
                        }
                    }
                }
            }
        }else{
            Block{
                Txt(w.label,bright,17,true)
                Txt(if(c.refBusy)"主控维护中" else if(c.ready)"已连接" else "正在请求通道或 USB 权限",mint)
                if(c.ready){
                    if(w is Wifi)Txt("WSS 心跳往返   "+if(c.bridgeMs>0)"${c.bridgeMs} ms" else "等待回复",muted,13)
                    Txt("主控位置反馈   "+if(c.live)"${c.latency} ms  ·  ${c.hz} Hz" else "未开启",if(c.feedbackSlow)amber else muted,13)
                }
                c.account?.let{d->Txt("操作员  "+d.user,muted);Txt("SPKI SHA-256  "+d.pin.chunked(8).joinToString(" "),muted,11,mono=true)}
                if(!c.refBusy)Line{
                    if(c.ready)Chip("读取并同步",Modifier.weight(1f),mint){c.sync()}
                    Chip(if(c.ready)"退出并断开" else "取消连接",Modifier.weight(1f),red){c.disconnect()}
                }
            }
            if(c.ready&&!c.refBusy)GearPanel(c)
            if(c.ready)RefFirmwarePanel(c)
            if(w is Wifi&&c.ready&&!c.refBusy)FirmwarePanel(c)
            if(w is Wifi&&c.ready)w.network?.let{net->
                Block{
                    Txt("设备网络",bright,16,true)
                    Txt("轻点或长按地址即可复制",muted,12)
                    Txt("当前连接 · HTTPS / WSS",muted,12)
                    NetworkAddress(endpoint(w.ip)!!.authority,c)
                    Txt("IPv4 · "+(if(net.fixed4)"固定" else "DHCP"),muted,12)
                    NetworkAddress(net.ip4,c)
                    Txt("IPv6 · "+(if(net.fixed6)"固定 /64" else "SLAAC"),muted,12)
                    if(net.ip6.isEmpty())Txt("未获取",muted,13)
                    net.ip6.forEach{NetworkAddress(it,c)}
                    Txt("mDNS · "+if(net.discovering)"已广播" else "未就绪",muted,12)
                    NetworkAddress(net.mdns,c)
                    Txt("自定义域名",muted,12)
                    NetworkAddress(net.domain,c,"未设置")
                    net.ports?.let{PortEditor(c,it)}
                }
            }
            c.account?.let{d->
                var old by remember(d){mutableStateOf("")}
                var nextUser by remember(d){mutableStateOf(d.user)}
                var nextPw by remember(d){mutableStateOf("")}
                Block{
                    Txt("更改账户",bright,16,true)
                    Field("当前密码",old,pw=true){old=it}
                    Field("用户名",nextUser){nextUser=it}
                    Field("新密码，留空则仅改名",nextPw,pw=true){nextPw=it}
                    Txt("用户名、密码各 1–64 UTF-8 字节。保存后需重新登录。",muted,12)
                    Chip("保存并退出",Modifier.fillMaxWidth(),mint){c.change(old,nextUser,nextPw);old="";nextPw=""}
                }
            }
        }
        Block{
            Txt("三维显示",bright,17,true)
            Txt("FPS 表示模型渲染帧率，画面静止时可降至 0。Hz 表示每秒收到的主控位置回复数。",muted,12)
            Toggle("辅助旋转环",c.showRing){c.showRing=it}
            Toggle("半透明目标模型",c.showGoal){c.showGoal=it}
            Toggle("显示运动轨迹",c.showPath){c.showPath=it}
            Toggle("显示估算工作空间",c.workspace){c.workspace=it}
            Chip("清除轨迹"){c.clearTrail()}
        }
        Block{
            Txt("操作提示",bright,17,true)
            Txt("拖动关节中心或臂段联动，拉旋转环只转一轴。双击臂段锁住两端，点空白取消选中。拖空白转视角，双指平移、缩放。切换至末端模式可选择 XYZ 轴。",muted,13)
            Txt("连接后默认预览。确认现场安全后再使能、同步和开启实时反馈。失能可能导致机械臂下落。软件停止无法替代实体急停。",amber,13)
            Txt("Dummy Control   "+BuildConfig.VERSION_NAME+"   ·   Native GLES 3",muted,12,true)
            Txt("模型基于 Dummy-B V2 装配体。来源及许可见项目说明。",muted,12)
        }
    }
}
