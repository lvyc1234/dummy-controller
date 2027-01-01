package io.github.lvyc1234.dummy

import android.app.Application
import android.net.Uri
import android.os.SystemClock
import androidx.compose.runtime.*
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import kotlinx.coroutines.*
import org.json.JSONObject
import kotlin.math.*

fun now()=SystemClock.elapsedRealtime()
class Control(private val app:Application):AndroidViewModel(app){
    val store=Store(app)
    var page by mutableIntStateOf(3)
    var sidebar by mutableStateOf(false)
    var selected by mutableIntStateOf(1)
    var highlight by mutableStateOf(false)
    fun selectJoint(i:Int){selected=i;highlight=true;mode=0}
    var mode by mutableIntStateOf(0)
    var axis by mutableIntStateOf(0)
    var camera by mutableStateOf(0 to 0)
    var q by mutableStateOf(Robot.home)
        private set
    var goal by mutableStateOf<Q?>(null)
        private set
    var speed by mutableIntStateOf(10)
    var locks by mutableStateOf(Locks())
        private set
    var showGoal by mutableStateOf(true)
    var showPath by mutableStateOf(true)
    var workspace by mutableStateOf(false)
    var showRing by mutableStateOf(true)
    var command by mutableStateOf(false)
    var holdPresetWrist by mutableStateOf(false)
        private set
    var waitingFor by mutableStateOf("")
        private set
    var trail by mutableStateOf(listOf<V>())
    var desired by mutableStateOf(listOf<V>())
    var live by mutableStateOf(false)
        private set
    var syncing by mutableStateOf(false)
        private set
    var ready by mutableStateOf(false)
        private set
    var wire by mutableStateOf<Wire?>(null)
        private set
    var account by mutableStateOf<Device?>(null)
    var devices by mutableStateOf(store.history())
    var found by mutableStateOf(setOf<String>())
    var scanning by mutableStateOf(false)
    var latency by mutableLongStateOf(0)
    var hz by mutableIntStateOf(0)
    var fps by mutableIntStateOf(0)
    var bridgeMs by mutableLongStateOf(0)
        private set
    var remainingMs by mutableLongStateOf(-1)
        private set
    var feedbackSlow by mutableStateOf(false)
        private set
    var waitForFeedback by mutableStateOf(false)
    var banner by mutableStateOf("")
    val log=mutableStateListOf<String>()
    var programs by mutableStateOf(store.read().ifEmpty{listOf(Program("示教 01",emptyList()))})
    var index by mutableIntStateOf(0)
    val active get()=programs[index]
    var cycle by mutableStateOf(false)
    var recording by mutableStateOf(false)
    var running by mutableStateOf(false)
        private set
    var cursor by mutableIntStateOf(-1)
    private var toast:Job?=null
    private var plan:Motion?=null
    private var singleIndex:Int?=null
    private var planning:Job?=null
    private var maintenance:Job?=null
    private var calibrating by mutableStateOf(false)
    private var disabled by mutableStateOf(false)
    private var disableAt by mutableLongStateOf(0)
    private var reader=Lines()
    private var feedback=Feedback()
    private var pingAt=0L
    private var requiredSample=0L
    private var lastMotionSample=0L
    private var lastPong=0L
    private var manualPing=false
    private var lastPing=0L
    private var lastRx=0L
    private var count=0
    private var window=0L
    private var modeAt=0L
    private var enableAt by mutableLongStateOf(0)
    private var readOnce by mutableStateOf(false)
    private var sent:Q?=null
    private var jog:Jog?=null
    private var wrist:WristWatch?=null
    private var lastProgress=0L
    private var progressQ=Robot.home
    private var hintAt=0L
    private fun hint(message:String){
        if(banner!=message||now()-hintAt>1400){hintAt=now();say(message)}
    }
    private var dragging by mutableStateOf(false)
    private var inputTime=0L
    private var lastWrite=0L
    private var usbStarted by mutableStateOf(false)
    private var resample=false
    private var syncLocked:Q?=null
    private var changing=false
    private var lastRecord=0L
    private var discovery:Discovery?=null
    private var connectingAt=0L
    var bridge by mutableStateOf<BridgeInfo?>(null)
        private set
    var updating by mutableStateOf(false)
        private set
    var serviceText by mutableStateOf("")
        private set
    var progress by mutableIntStateOf(0)
        private set
    var trialUntil by mutableLongStateOf(0)
        private set
    private var rebooting=false
    private var serviceJob:Job?=null
    private var generation=0
    private var firmware:Firmware? by mutableStateOf(null)
    val targetVersion get()=firmware?.version
    val canMaintain get()=canRef && wire is Wifi
    val canRef get()=ready&&!busy&&!live&&!recording&&!dragging&&!readOnce&&sent==null
    internal var refInfo by mutableStateOf<RefInfo?>(null)
        private set
    private var refFile by mutableStateOf<RefFirmware?>(null)
    val refVersionLabel get()=refFile?.version
    var refText by mutableStateOf("")
        private set
    var refBusy by mutableStateOf(false)
        private set
    var refCommitted by mutableStateOf(false)
        private set
    var refPermission by mutableStateOf(false)
        private set
    private var refReply:CompletableDeferred<String>?=null
    private var fileEpoch=0
    fun refreshRef(){
        val w=wire?:return
        if(!canRef)return say("请先停止操作，关闭实时反馈")
        fileEpoch++;generation++;refInfo=null;refFile=null
        updating=true;refBusy=true;progress=0;refText="正在读取主控版本…"
        serviceJob=viewModelScope.launch{
            try {
                refInfo=when(w){
                    is Wifi->RefWifi(w).read()
                    is Cable->{
                        val response=CompletableDeferred<String>()
                        refReply=response
                        if(!w.write("?REF"))throw Notice("USB 未连接")
                        val line=withTimeoutOrNull(1800){response.await()}
                            ?:throw Notice("主控未响应，首次启用须通过 ST-Link 安装 REF1 引导和应用")
                        RefInfo.fromUsb(line)
                    }
                    else->throw Notice("尚未连接主控")
                }
                refText=""
            }catch(e:Exception){
                if(wire===w)refText=(e as? Notice)?.reason?:"未读到 REF1，请检查连接、主控引导及 ESP32 版本"
            }finally{
                if(wire===w){
                    refReply=null;serviceJob=null;refBusy=false;updating=false;lastRx=now()
                }
            }
        }
    }
    fun selectRef(uri:Uri){
        val before=refInfo?:return
        if(!canRef||!before.canInstall)return say("请结束当前操作后刷新主控状态")
        val epoch=++fileEpoch
        refFile=null;refText="校验 A、B 双槽签名、向量与摘要…"
        viewModelScope.launch{
            val result=withContext(Dispatchers.IO){runCatching{
                app.contentResolver.openInputStream(uri)!!.use{RefFirmware.read(it)}.also{it.forDevice(before)}
            }}
            if(epoch!=fileEpoch)return@launch
            refFile=result.getOrNull()
            refText=refFile?.let{"已验签 "+it.version+" · "+before.inactive+" 槽 "+it.forDevice(before).payload.size+" 字节"}
                ?:(result.exceptionOrNull() as? Notice)?.reason?:"主控文件无效或无法读取"
        }
    }
    private suspend fun reopenRef(old:Wire,uid:String?){
        val channel=if(old is Cable)Cable(app,viewModelScope,checkNotNull(uid)) else old
        val opened=CompletableDeferred<Unit>()
        reader=Lines()
        val ok:()->Unit={opened.complete(Unit)}
        val rx:(String)->Unit={text->viewModelScope.launch{
            if(wire===channel)runCatching{reader.accept(text,::receive)}.onFailure{disconnect("异常数据流")}
        }}
        val lost:()->Unit={
            if(!opened.completeExceptionally(Notice("控制通道未恢复")))viewModelScope.launch{
                if(wire===channel)disconnect((channel as? Wifi)?.channelError?:"USB 通道断开")
            }
        }
        try {
            if(channel is Wifi)withContext(Dispatchers.IO){channel.openChannel(ok,rx,lost)}
            else (channel as Cable).start(ok,rx,lost)
            if(withTimeoutOrNull(15000){opened.await();true}!=true)throw Notice("控制通道重连超时")
            check(wire===old)
            wire=channel
        }catch(e:Exception){
            if(channel!==old)channel.close()
            throw e
        }
    }
    fun installRef(rollback:Boolean,safe:Boolean){
        val w=wire?:return
        val before=refInfo?:return
        val image=if(rollback)null else refFile?:return
        if(!canRef||!foreground||!safe||!before.canInstall||rollback&&!before.canRollback)
            return say("请先停止操作、失能并确认安全")
        val uid=(w as? Cable)?.refSerial
        if(w is Cable&&uid==null)return say("无法确认 USB 序列号，已停止")
        val link:RefLink=if(w is Wifi)RefWifi(w) else RefUsb(app,viewModelScope,uid!!,{refPermission=it},{foreground})
        fileEpoch++;generation++;updating=true;refBusy=true;progress=0;rebooting=true
        refText="准备独占主控维护通道…"
        cancel();resetProfile();disabled=false;usbStarted=false
        serviceJob=viewModelScope.launch{
            var verified:RefInfo?=null
            try{
                if(w is Wifi){w.retireSocket();delay(450)}else (w as Cable).release()
                val after=updateRef(link,before,image){text,pct,committed->
                    refText=text;progress=pct;refCommitted=committed
                }
                verified=after
                refText="已验证 "+after.version+"，正在恢复连接…"
                (link as? RefUsb)?.detach()
                reopenRef(w,uid)
                refInfo=after;refFile=null;lastRx=now();lastPing=0;lastPong=0;pingAt=0
                refText="已验证 "+after.slot+" 槽 "+after.version+"，连接已恢复，未自动使能。"
                note(refText)
                rebooting=false;refBusy=false;refCommitted=false;updating=false;serviceJob=null
                page=3;identifyController()
            }catch(e:Exception){
                if(wire===w){
                    val msg=when {
                        verified!=null->"已验证主控 "+verified.version+"，请重新连接，未自动使能。"
                        e is Notice->e.reason
                        e is CancellationException->"已中止本端主控维护，请核对运行槽位和版本"
                        else->"主控维护未确认，请保持动力隔离，重新连接核对版本和槽位"
                    }
                    disconnect(msg);serviceText=msg;page=3
                }
            }finally{
                (link as? RefUsb)?.detach()
            }
        }
    }
    fun cancelRef(){
        if(!refBusy)return
        if(refCommitted)return say("已提交主控切换，正在核对结果")
        refText="正在取消，请保持连接…"
        serviceJob?.cancel()
    }
    private fun updateBridge(info:BridgeInfo){
        bridge=info
        trialUntil=if(info.state=="trial")now()+info.trial*1000L else 0L
    }
    fun refreshBridge(){
        val w=wire as? Wifi?:return
        if(!ready||updating)return
        val serial=++generation
        viewModelScope.launch{
            val r=withContext(Dispatchers.IO){runCatching{w.systemInfo()}}
            if(wire!==w||serial!=generation||updating)return@launch
            r.onSuccess{updateBridge(it)}.onFailure{serviceText=(it as? Notice)?.reason?:"暂时无法读取，请刷新"}
        }
    }
    fun savePorts(next:ExtraPorts,safe:Boolean){
        val w=wire as? Wifi?:return
        val original=w.network?.ports?:return
        if(!canMaintain||!safe||bridge?.state!="idle"||bridge?.valid!=true)return say("请先结束操作并确认安全")
        if(runCatching{next.body()}.isFailure)return say("请检查附加端口")
        if(next==original&&next.httpOn==next.httpReady&&next.httpsOn==next.httpsReady)return say("端口未变更")
        val host=endpoint(w.ip)!!.host
        val address=Endpoint(host,if(next.httpsOn)next.https else 443).authority
        generation++;updating=true;rebooting=true;cancel()
        serviceText="正在保存端口…"
        serviceJob=viewModelScope.launch{
            val result=withContext(Dispatchers.IO){runCatching{w.savePorts(next)}}
            if(wire!==w)return@launch
            rebooting=false;updating=false;serviceJob=null
            val error=result.exceptionOrNull()
            if(error!=null||result.getOrNull()==true){
                val msg=if(error==null)"端口已保存，重启后请连接 $address。固定 443 仍可用。"
                    else (error as? Notice)?.reason?:"未确认端口变更，请通过 443 重新连接核对。"
                disconnect(msg);serviceText=msg;page=3
            }else{serviceText="端口未变更";say(serviceText)}
        }
    }
    fun selectFirmware(uri:Uri){
        val info=bridge?:return
        if(!canMaintain)return say("请停止操作并退出实时反馈")
        val serial=++generation
        firmware=null;serviceText="正在校验签名与 SHA-256…";progress=0
        viewModelScope.launch{
            val r=withContext(Dispatchers.IO){runCatching{
                app.contentResolver.openInputStream(uri)!!.use{Firmware.read(it,info)}
            }}
            if(serial!=generation)return@launch
            firmware=r.getOrNull()
            serviceText=firmware?.let{"已校验版本 "+it.version+" · "+(it.data.size/1024)+" KiB"}
                ?:(r.exceptionOrNull() as? Notice)?.reason?:"文件无效或无法读取"
        }
    }
    fun maintain(action:String,safe:Boolean=false,ssid:String="",password:String=""){
        val w=wire as? Wifi?:return
        val before=bridge?:return
        val trialAction=action=="wifi/confirm"||action=="wifi/cancel"
        val image=firmware
        if(updating||!ready||trialAction!=(trialUntil!=0L))return
        if(!trialAction&&(!canMaintain||!safe||!before.valid||before.state!="idle"))
            return say("请先停止操作，关闭实时反馈并确认安全")
        if(action=="ota/finish"&&image==null||action=="ota/rollback"&&before.previous.isEmpty())return
        generation++;updating=true;progress=0;serviceText="正在准备…"
        cancel()
        serviceJob=viewModelScope.launch{
            var started=false
            suspend fun post(path:String,data:ByteArray=byteArrayOf(),offset:Int?=null)=withContext(Dispatchers.IO){
                w.service(path,data,offset)
            }
            try{
                if(action.startsWith("wifi/")){
                    post(action,if(action=="wifi/try")wifiData(ssid,password) else byteArrayOf())
                    if(action=="wifi/confirm"){
                        updateBridge(withContext(Dispatchers.IO){w.systemInfo()})
                        serviceText="新网络已确认，重启后继续使用。"
                    }else{
                        val address=w.network?.mdns.orEmpty()
                        disconnect(if(action=="wifi/try")"请切到新网络并在 3 分钟内重新登录确认" else "正在恢复原网络")
                        serviceText=if(action=="wifi/try")"请切换手机 Wi-Fi，通过 "+address+" 或局域网发现重新登录，3 分钟内确认替换。超时自动恢复。"
                            else "正在恢复原网络，请稍后重新连接。"
                    }
                    return@launch
                }
                val target=if(action=="ota/finish"){
                    val bytes=image!!.data
                    serviceText="正在写入备用分区，请保持前台与供电"
                    post("ota/start",bytes.copyOfRange(0,160));started=true
                    for(i in 160 until bytes.size step 4096){
                        val end=min(i+4096,bytes.size)
                        post("ota/chunk",bytes.copyOfRange(i,end),i-160)
                        progress=(end-160)*100/(bytes.size-160)
                    }
                    image.version
                }else before.previous
                serviceText="等待设备校验、重启和自检…"
                rebooting=true
                try{post(action)}catch(e:Notice){rebooting=false;throw e}catch(_:java.io.IOException){
                    // Final response can be lost after a successful commit. Never resend it.
                }
                w.retireSocket()
                val until=now()+140000
                var resumed=false
                var after:BridgeInfo?=null
                while(now()<until){
                    delay(3000)
                    try{
                        if(!resumed){post("resume");resumed=true}
                        val info=withContext(Dispatchers.IO){w.systemInfo()}
                        if(info.valid&&info.boot!=before.boot){after=info;break}
                    }catch(e:CancellationException){throw e}catch(_:Exception){}
                }
                val result=after?:throw Notice("无法自动验证，请重新登录核对版本，设备可能已回滚")
                val opened=CompletableDeferred<Unit>()
                reader=Lines()
                withContext(Dispatchers.IO){
                    w.openChannel({opened.complete(Unit)},{text->viewModelScope.launch{
                        if(wire===w)reader.accept(text,::receive)
                    }},{
                        if(!opened.completeExceptionally(Notice("控制通道未恢复")))viewModelScope.launch{
                            if(wire===w&&!rebooting)disconnect(w.channelError)
                        }
                    })
                }
                withTimeout(15000){opened.await()}
                lastRx=now();pingAt=0;lastPing=0;page=3;disabled=false;firmware=null
                updateBridge(result)
                serviceText=if(result.confirms(before,target))"已验证版本 "+target+"，连接已恢复，未自动使能。"
                    else "运行版本与预期不符，请检查是否已回滚。"
                note(serviceText)
            }catch(e:Exception){
                if(started&&!rebooting)withContext(NonCancellable+Dispatchers.IO){runCatching{w.service("ota/abort")}}
                if(wire===w){
                    val msg=(e as? Notice)?.reason?:"操作中断，请核对连接与设备状态"
                    if(rebooting||e is java.io.IOException)disconnect(msg)
                    serviceText=msg
                }
            }finally{
                if(wire===w){
                    val reopened=rebooting
                    rebooting=false;updating=false;lastRx=now();serviceJob=null;refreshBridge()
                    if(reopened||trialAction&&trialUntil==0L)identifyController()
                }
            }
        }
    }

    var refProfile by mutableStateOf(false)
        private set
    var independentSpeed by mutableStateOf(false)
        private set
    private var speedProbeAt by mutableLongStateOf(0L)
    private val reportsArrival get()=gear.version>=1_000_038
    private fun resetProfile(){
        speedProbeAt=0L
        independentSpeed=false
        refProfile=false
        Robot.ref1=false
    }
    private fun checkSpeed(){
        refProfile=gear.version>0
        if(Robot.ref1!=refProfile){Robot.ref1=refProfile;clearTrail()}
        independentSpeed=false
        speedProbeAt=0L
        if(refProfile&&ready&&send("?J6"))speedProbeAt=now()
    }
    internal val gear=GearLink(::send,::gearReceived)
    private fun identifyController(){
        resetProfile()
        gear.reset()
        Robot.gears=Gears.original
        gear.read(now())
    }
    private fun gearReceived(){
        val report=gear.frame
        if(report?.active==true&&Robot.gears!=report.gears){
            Robot.gears=report.gears
            clearTrail()
        }
        if(!gear.allowed){
            page=3
            usbStarted=false;disabled=false
            resetProfile()
        }else checkSpeed()
        if(report!=null)note("电机配置 · #${report.revision} · ${report.state} · ${report.gears.csv}")
        if(gear.message.isNotEmpty())note(gear.message)
    }
    internal fun refreshGears(){
        if(!canRef||!foreground)return say("请先退出实时反馈并停止其他操作")
        gear.read(now())
    }
    internal fun saveGears(base:GearFrame,target:Gears,confirmed:Boolean){
        if(!canRef||!foreground||page!=3||!gear.save(base,target,confirmed,now()))
            return say("请重新读取并核对电机配置")
        usbStarted=false;disabled=false
    }
    private val profileReady get()=gear.allowed&&speedProbeAt==0L&&when{
        gear.configured->refProfile&&independentSpeed
        refProfile->gear.knownLegacy
        else->true
    }
    var foreground by mutableStateOf(true)
    val busy get()=gear.busy||speedProbeAt!=0L||updating||trialUntil!=0L||running||syncing||changing||calibrating||enableAt!=0L||disableAt!=0L
    val canCalibrate get()=ready&&profileReady&&gear.reference&&wire is Cable&&disabled&&!usbStarted&&!live&&!busy&&!recording&&!dragging&&!readOnce
    init{
        viewModelScope.launch{
            while(isActive){
                delay(when{live->8L;running->16L;else->35L})
                tick()
            }
        }
    }
    fun say(s:String){
        banner=s;toast?.cancel()
        val duration=2000L
        toast=viewModelScope.launch{delay(duration);banner=""}
    }
    private fun note(s:String){log.add(0,s.take(180));if(log.size>180)log.removeAt(log.lastIndex)}
    fun cameraAt(n:Int){camera=n to camera.second+1}
    private val paired=mutableMapOf<String,String>()
    private var scanResults:DiscoveryResults?=null
    fun pair(uri:Uri){
        if(scanning||wire!=null)return say("请等发现或连接结束")
        viewModelScope.launch{
            val device=withContext(Dispatchers.IO){
                runCatching{app.contentResolver.openInputStream(uri)!!.use(::pairing)}.getOrNull()
            }?:return@launch say("证书无效，请选择设备的公开 CRT 文件")
            paired[device.first]=device.second
            scan()
        }
    }
    fun scan(){
        if(scanning||wire!=null)return
        scanning=true;found=emptySet();scanResults=null
        val pins=devices.associate{it.ip to it.pin}
        var mismatch=false
        viewModelScope.launch{
            val builtIn=withContext(Dispatchers.IO){
                runCatching{app.assets.open("pairing.crt").use(::pairing)}.getOrNull()
            }
            if(builtIn!=null)paired.putIfAbsent(builtIn.first,builtIn.second)
            val results=DiscoveryResults(pins.keys,paired.keys)
            scanResults=results
            fun refresh(){found=results.visible{LocalRoutes.addresses(it).isNotEmpty()}}
            val d=Discovery(app){record->viewModelScope.launch{
                if(scanning&&scanResults===results){
                    results.advertise(record)
                    refresh()
                }
            }}
            discovery=d
            val expected=paired+pins
            try{
                runCatching{d.start(fresh=true)}
                val jobs=expected.map{(ip,pin)->launch{
                    var peer:java.net.InetAddress?=null
                    val observed=withContext(Dispatchers.IO){
                        runCatching{inspect(app,ip,pin){peer=it}}
                    }
                    observed.onSuccess{
                        results.confirm(ip,it,peer)
                        refresh()
                    }.onFailure{if(it is Notice&&it.pinMismatch)mismatch=true}
                }}
                delay(6500)
                jobs.joinAll()
            }finally{
                d.stop();discovery=null;scanning=false
            }
            if(mismatch)say("设备指纹不符，请核对证书")
            else if(found.isEmpty())say("未发现设备，请检查同一 Wi-Fi 和设备供电")
        }
    }
    fun inspectHost(host:String,expected:String="")=inspect(app,host,expected)
    fun confirmed(ip:String)=endpoint(ip)?.key?.takeIf{it in found&&it in paired}
        ?.let{scanResults?.confirmedPin(it)}
    fun quick(d:Device,pw:String){
        if(pw.isEmpty())return say("未保存密码，请输入后登录")
        connect(d,pw,true)
    }
    fun forget(ip:String){store.forget(ip);devices=store.history()}
    fun connect(d:Device?=null,password:String="",remember:Boolean=false){
        if(wire!=null||busy)return say("请先结束当前操作")
        val device=d?.let{original->
            val host=endpoint(original.ip)?.key?:return say("请输入有效地址和 HTTPS 端口，IPv6 加端口时使用方括号")
            original.copy(ip=host)
        }
        if(device!=null&&(!validField(device.user)||!validField(password)||
                !device.pin.matches(Regex("[0-9a-f]{64}"))))return say("检查地址、指纹和 1–64 字节的账户信息")
        val w=if(device==null)Cable(app,viewModelScope) else Wifi(app,device.ip,device.pin)
        wire=w;reader=Lines();connectingAt=now()
        fun main(block:()->Unit){viewModelScope.launch{if(wire===w)block()}}
        val ok={main{
            val verified=device?.let{it.copy(pin=(w as? Wifi)?.verifiedSpki?:it.pin)}
            ready=true;lastRx=now();lastPing=0;lastPong=0;pingAt=0;account=verified;disabled=false
            if(verified!=null){
                runCatching{store.save(verified,if(remember)password else "")}.onFailure{say("未能保存凭据")}
                devices=store.history()
            }
            note("已连接 "+w.label);say("连接成功 · 当前为本地预览")
            serviceText=""
            page=if(w is Wifi&&w.trial)3 else 0
            if(w is Wifi&&w.trial){trialUntil=now()+180000;refreshBridge()}
            else identifyController()
        }}
        val lost={main{if(!changing&&!rebooting)disconnect((w as? Wifi)?.channelError?:"USB 通道断开，请检查设备状态")}}
        val rx={text:String->main{runCatching{reader.accept(text,::receive)}.onFailure{disconnect("异常数据流")}}}
        viewModelScope.launch {
            try{
                if(w is Wifi)withContext(Dispatchers.IO){w.login(device!!.user,password,ok,rx,lost)}
                else (w as Cable).start(ok,rx,lost)
            }catch(e:Exception){
                if(wire===w&&device!=null&&e is Notice&&e.authFailed){
                    devices.knownDevice(device.ip)?.takeIf{it.pin==device.pin&&it.user==device.user}?.let{store.save(it)}
                    devices=store.history()
                    page=3
                }
                if(wire===w)disconnect(when(e){
                    is Notice->e.reason
                    is java.io.IOException->if(w is Wifi)connectionError(e,w.securePort) else "USB 通道连接失败"
                    else->"连接失败，请检查设备和网络"
                })
            }
        }
    }
    fun change(old:String,user:String,pw:String){
        val w=wire as? Wifi?:return
        val d=account?:return
        if(busy||live)return say("请先停止操作并关闭实时反馈")
        if(!validField(old)||!validField(user)||pw.isNotEmpty()&&!validField(pw))return say("请检查用户名和密码，最长 64 字节")
        changing=true
        viewModelScope.launch{
            val result=withContext(Dispatchers.IO){runCatching{w.account(old,user,pw)}}
            if(wire!==w)return@launch
            changing=false
            if(result.isSuccess){
                store.save(d.copy(user=user));devices=store.history();disconnect("账户已更新，请重新登录")
            }else disconnect((result.exceptionOrNull() as? Notice)?.reason?:"未确认修改结果，请重新登录")
        }
    }
    private fun send(cmd:String):Boolean {
        if(refBusy&&rebooting)return false
        if((updating||trialUntil!=0L)&&cmd!="!STOP"&&cmd!="?ping"&&cmd!="?status")return false
        if(!ready||wire?.write(cmd)!=true){if(ready)disconnect("发送失败，请现场确认");return false}
        if(cmd!="#GETJPOS"&&cmd!="?ping"&&cmd!="?STATE")note("↑ $cmd")
        return true
    }
    fun disconnect(reason:String="已退出连接"){
        val w=wire?:return
        val why=if(calibrating)"USB 中断，零位未确认，请核实" else reason
        resetProfile();gear.reset();Robot.gears=Gears.original
        if(live||syncing||enableAt!=0L)w.write("!STOP")
        generation++;serviceJob?.cancel();serviceJob=null;trialUntil=0;updating=false;rebooting=false
        fileEpoch++;refInfo=null;refFile=null;refText="";refReply=null;refBusy=false;refPermission=false;refCommitted=false
        firmware=null;progress=0;bridge=null;serviceText=""
        cancel();wire=null;ready=false;account=null;changing=false;usbStarted=false
        holdPresetWrist=false
        disabled=false;bridgeMs=0;pingAt=0;manualPing=false
        w.close()
        if(w is Wifi)viewModelScope.launch(Dispatchers.IO){w.logout()}
        note(why);say(why)
    }
    private fun resetFeedback(){
        feedback=Feedback();feedbackSlow=false;requiredSample=0;lastMotionSample=0
        count=0;window=now();hz=0;latency=0;lastWrite=0
        readOnce=false;resample=false
    }
    private fun cancel(){
        planning?.cancel();planning=null;plan=null;running=false;cursor=-1;goal=null;sent=null
        maintenance?.cancel();maintenance=null;calibrating=false;remainingMs=-1;waitingFor=""
        dragging=false;jog=null;wrist=null;record(false);syncing=false;live=false
        enableAt=0;disableAt=0;modeAt=0;syncLocked=null
        resetFeedback()
    }
    fun stop(reason:String="已停止本地操作"){
        if(refBusy&&rebooting){
            cancelRef()
            return say("维护中无法发送软件停止，请保持动力隔离")
        }
        val writing=calibrating
        wrist?.let{watch->sent?.let{note(watch.diagnostic(q,it)+" · 往返 ${latency}ms")}}
        cancel()
        usbStarted=false;disabled=false
        val message=if(writing)"写入结果不确定，请核实零位" else reason
        note(message)
        if(ready&&send("!STOP"))say(if(message=="已停止本地操作")"已请求软件停止，请核实真机" else message)
        else say(message)
    }
    fun background(){
        foreground=false
        if(refBusy){if(!refPermission&&!refCommitted)cancelRef()}
        else if(updating&&!rebooting)serviceJob?.cancel()
        if(live||syncing||enableAt!=0L||calibrating)stop("离开前台，已请求停止") else cancel()
    }
    override fun onCleared(){discovery?.stop();wire?.close()}
    fun enable(){
        if(!ready||busy||live||readOnce)return say("请先连接并结束当前操作")
        if(!profileReady)return say("请在设备页重新读取主控电机配置")
        gear.invalidateWrite()
        disabled=false
        if(send("!START"))enableAt=now()
    }
    fun disable(){
        if(updating||trialUntil!=0L)return say("维护中")
        if(!ready)return say("请先连接设备")
        gear.invalidateWrite()
        if(live||syncing||running||enableAt!=0L)send("!STOP")
        cancel()
        usbStarted=false;disabled=false
        if(send("!DISABLE")){disableAt=now();say("已请求失能，注意重力下落")}
    }
    fun applyHomeOffset(){
        val cable=wire as? Cable?:return say("写入零位仅支持主控 USB OTG")
        if(!canCalibrate)return say("请先关闭实时反馈并等待失能回复")
        disabled=false;calibrating=true
        note("USB Fibre · 核对六轴零位接口")
        say("正在核对主控接口，请保持连接")
        maintenance=viewModelScope.launch {
            val result=try{
                cable.applyHomeOffset()
                "主控已响应，请逐轴核实零位，勿重复写入"
            }catch(e:CancellationException){throw e}
            catch(e:Notice){e.reason}
            catch(_:Exception){"零位写入未确认，请核实设备"}
            if(wire===cable&&calibrating){
                maintenance=null;calibrating=false
                clearTrail()
                disconnect(result)
            }
        }
    }
    fun toggle(){
        if(live||syncing){
            if(running||sent!=null||dragging)stop("已请求停止，返回预览") else {cancel();say("本地预览")}
            return
        }
        if(!ready||busy||readOnce)return say("请连接、使能并等待同步")
        if(!profileReady)return say("请在设备页核对电机配置")
        if(wire is Cable&&!usbStarted)return say("USB 需先手动使能，防止残留目标")
        gear.invalidateWrite()
        finishDrag();record(false);syncing=true;clearTrail();resetFeedback()
        if(send("#CMDMODE 2"))modeAt=now()
    }
    fun sync(){
        if(!ready||busy||dragging||readOnce)return say("请先连接并结束操作")
        if(!live)resetFeedback()
        readOnce=true;query(now())
    }
    private val wantsRest get()=plan?.wantsRest==true||wrist?.wantsRest==true
    private fun query(t:Long){
        if(!feedback.due(t)||t-lastWrite<12)return
        val retry=feedback.probe!=0L
        val rest=wantsRest
        if(send(if(rest)"?STATE" else "#GETJPOS")){
            feedback.asked(t,rest)
            if(retry)note("位置查询无有效回复，仅重试读取")
        }
    }
    private fun heartbeat(manual:Boolean=false){
        val t=now()
        if(pingAt!=0L&&t-pingAt<2000){manualPing=manualPing||manual;return}
        if(send("?ping")){pingAt=t;lastPing=t;manualPing=manual}
    }
    private fun lostFeedback(t:Long){
        val why=when{
            wire !is Wifi->"USB 未收到有效位置"
            lastPong!=0L&&t-lastPong<1800->"无线桥在线，主控位置无响应"
            else->"未收到位置反馈，请检查连接"
        }
        if(live||syncing)stop("$why，已请求停止")
        else {resetFeedback();say("$why，请检查使能")}
    }
    private fun receive(s:String){
        val t=now();lastRx=t
        if(s.startsWith("REF1 ")&&refReply!=null){refReply?.complete(s);return}
        if(gear.receive(s,t))return
        if(syncing&&feedback.probeReply(s,t)){
            if(reportsArrival&&!feedback.presetReport)return stop("主控状态未确认，请核实主控和无线桥版本")
            query(t);return
        }
        if(s=="ok J6/1 v=1..100 modes=1,2,3"){
            if(speedProbeAt!=0L&&t-speedProbeAt in 0..1400&&refProfile&&gear.allowed)
                independentSpeed=true
            speedProbeAt=0L
            return
        }
        val isReport=s.startsWith("STATE1 ")&&live&&wantsRest
        if(s=="@pong"){
            if(pingAt!=0L){
                bridgeMs=(t-pingAt).coerceAtLeast(1);lastPong=t;pingAt=0
                if(manualPing)note("↓ 无线桥往返 $bridgeMs ms")
                manualPing=false
            }
            return
        }
        if(s=="@rejected"||s=="@uart_error"||s=="255"||s.startsWith("error")){
            if(speedProbeAt!=0L){speedProbeAt=0L;independentSpeed=false}
            note("↓ $s");if(live||syncing)stop("主控拒绝或队列异常") else say("指令未确认");return
        }
        if(s=="Disabled ok"&&disableAt!=0L){
            disableAt=0;disabled=true;note("↓ $s");say("已收到失能回复，注意支撑");return
        }
        if(s=="Started ok"&&enableAt!=0L){
            if(wire is Cable)usbStarted=true
            enableAt=0;note("↓ $s");say("使能已回复，请开启实时反馈");return
        }
        if(syncing&&modeAt!=0L&&s.endsWith("Set command mode to [2]")){
            modeAt=0;note("↓ $s")
            if(reportsArrival){
                feedback.probeRest(t)
                send("?STATE")
            }else query(t)
            return
        }
        // Queue depth and "ok" are acknowledgements, never joint measurements.
        if(s=="ok J6 accepted"&&wrist?.verifying==true){
            wrist?.acknowledge()
            note("↓ $s")
            return
        }
        if(s=="ok"||s.toIntOrNull() in 0..16){
            if(s.toIntOrNull() in 0..3 && live)stop("主控队列拥堵，已请求停止")
            return
        }
        val report=if(isReport)ControllerFrame.parse(s)?:return stop("主控到位反馈校验失败") else null
        val a=report?.q?:Robot.parse(s)
        if(a==null){note("↓ $s");return}
        if(!live&&!syncing&&!readOnce)return
        if(feedback.expired(t,sent!=null))return lostFeedback(t)
        if(!feedback.accept(t,isReport))return
        latency=feedback.latency;feedbackSlow=false
        if(++count>=10||t-window>=1000){
            hz=(count*1000L/(t-window).coerceAtLeast(1)).toInt();count=0;window=t
        }
        if(readOnce){note("↓ $s");readOnce=false}
        if(syncing&&modeAt==0L){
            syncing=false;live=true;syncLocked=a;say("已同步 · 实时控制开启")
        }
        update(a)
        if(resample){resample=false;readOnce=true}
        if(live&&syncLocked?.let{base->a.indices.any{locks.mask.has(it)&&abs(a[it]-base[it])>0.35}}==true)
            return stop("锁定关节出现偏移，请现场核实")
        if(!running&&sent!=null){
            val waypoint=sent!!
            val watch=wrist
            if(watch!=null){
                watch.sample(t,feedback.samples,a,waypoint,report)?.let{return stop(it+"，已请求停止")}
                if(watch.complete&&watch.releasing)note("松手到位 · "+watch.diagnostic(a,waypoint))
            }else if(waypoint.diff(progressQ)-waypoint.diff(a)>.05){
                // A jittering idle axis is not progress toward the pending step.
                progressQ=a;lastProgress=t
            }
            if(watch?.complete?:(waypoint.diff(a)<=0.100001)){
                sent=null;wrist=null
                if(!dragging)goal=null
            }
        }
        if(live)advance(t,report)
    }
    private fun tick(){
        val t=now()
        if(!live&&running)advance(t)
        if(!ready){if(wire!=null&&t-connectingAt>30000)disconnect("连接超时");return}
        if(changing||calibrating||updating)return
        gear.tick(t)
        if(speedProbeAt!=0L&&t-speedProbeAt !in 0..1400){
            speedProbeAt=0L
            if(gear.configured)say("独立速度查询超时，请在设备页刷新主控配置")
        }
        if(syncing&&reportsArrival&&feedback.probeOverdue(t))
            return stop("主控状态查询超时，请核实固件与连接")
        if(!ready)return
        if(wire is Wifi&&t-lastRx>9000)return disconnect("连接无响应")
        if(enableAt!=0L&&t-enableAt>2500)return stop("使能未确认，已请求停止")
        if(disableAt!=0L&&t-disableAt>2500){disableAt=0;say("未确认失能，请检查设备")}
        if(modeAt!=0L&&t-modeAt>1800){cancel();say("模式未确认，请检查使能");return}
        val active=running||dragging||sent!=null
        if(wire is Wifi&&t-lastPing>(if(feedbackSlow)750 else 2800)){
            heartbeat()
            if(!ready)return
        }
        if(!live&&!readOnce&&(!syncing||modeAt!=0L))return
        if(feedback.expired(t,sent!=null))return lostFeedback(t)
        if(live){
            feedbackSlow=!feedback.fresh(t)
            if(sent!=null&&!running && wrist==null && t-lastProgress>1800)return stop("短步未到位，请检查设备")
            advance(t)
        }
        if(!ready||(!live&&!syncing&&!readOnce))return
        val period=if(active)8L else 60L
        if(feedback.pending||readOnce||syncing||t-feedback.lastRead>=period)query(t)
    }
    private fun canWrite(t:Long)=live&&ready&&feedback.fresh(t)&&!feedback.pending&&
        feedback.samples>=requiredSample&&feedback.samples>lastMotionSample&&t-lastWrite>=24

    private fun writeTarget(b:Q,v:Double,t:Long,independent:JointSpeeds?=null):Boolean{
        if(independent!=null&&!independentSpeed){stop("主控独立速度未确认");return false}
        if(!canWrite(t)||!send(independent?.packet(b)?:Robot.packet(b,v)))return false
        if(sent==null){lastProgress=t;progressQ=q}
        sent=b;lastWrite=t;lastMotionSample=feedback.samples
        return true
    }
    private fun advance(t:Long,report:ControllerFrame?=null){
        val m=plan
        if(m!=null){
            val starting=m.dest==null
            val result=m.tick(t,q,locks,live,feedback.samples,canWrite(t),feedback.estimate,report)
            cursor=singleIndex?:m.index;goal=m.dest
            if(m.preset!=null&&starting&&m.dest!=null)desired=m.path().map{Robot.forward(it).tip}
            remainingMs=if(m.remaining<=0)m.remaining else ((m.remaining+99)/100)*100
            waitingFor=if(remainingMs==0L)m.preset?.waiting.orEmpty() else ""
            when(result){
                is Motion.Output.Failure->{
                    if(live&&sent!=null)m.preset?.let{note(it.diagnostic(q,sent!!))}
                    if(live&&sent!=null)stop(result.message) else {finishPlan();say(result.message)}
                }
                is Motion.Output.Send->{
                    if(writeTarget(result.q,result.speed,t,result.independent)&&m.preset!=null)
                        note(m.preset.label+" · J6 "+(if(m.preset.hold)"保持 " else "回到 ")+result.q[5].f()+
                            "° · "+if(m.wantsRest)"主控到位反馈" else "位置反馈")
                }
                is Motion.Output.Preview->update(result.q)
                Motion.Output.Complete->{
                    if(live&&m.preset!=null)m.dest?.let{note(m.preset.diagnostic(q,it))}
                    finishPlan()
                    say("执行完成")
                }
                null->Unit
            }
            return
        }
        wrist?.let{watch->
            val waypoint=sent?:return stop("J6 目标丢失，已请求停止")
            if(watch.expired(t))return stop(watch.timeout()+"，已请求停止")
            if(watch.releasing){
                if(!watch.canHold(feedback.samples)||!canWrite(t))return
                val hold=watch.prepare(feedback.samples,q,waypoint,locks,speed)
                    ?:return stop("J6 保持条件变化，已请求停止")
                if(writeTarget(hold.q,hold.speed,t,hold.rates)){
                    watch.dispatched(t)
                    goal=hold.q
                    note("J6 松手 · 上一目标 ${waypoint[5].f()}° · 保持 ${hold.q[5].f()}° · "+
                        if(hold.rates!=null)"分轴 ${hold.speed.toInt()} 档" else "同步速度")
                }
                return
            }
        }
        val intent=jog?:return
        if(!dragging||!canWrite(t)||!Robot.inRange(q))return
        val step=intent.command(q,speed,feedback.leadMs(speed),locks.mask,t,::constrained)?:return
        if(step.q==sent)return
        guard(q,step.q,locks)?.let{return hint(it)}
        if(writeTarget(step.q,step.speed,t)){
            if(step.wrist){
                if(wrist==null)wrist=WristWatch(q[5],t,feedback.presetReport&&refProfile,independentSpeed)
                wrist?.dispatched(t)
            }
            intent.accepted(step,t)
        }
    }
    private fun finishPlan(){
        plan=null;running=false;sent=null;cursor=-1;goal=null;remainingMs=-1;waitingFor=""
    }
    private var trailOrigin:V?=null
    private fun update(a:Q){
        q=a
        val tip=Robot.forward(a).tip
        if(showPath&&((trail.lastOrNull()?:trailOrigin)?.minus(tip)?.length()?:2.0)>0.6){
            val start=if(trail.isEmpty())listOfNotNull(trailOrigin) else trail
            trail=(start+tip).takeLast(600);trailOrigin=null
        }
        if(recording&&now()-lastRecord>=160&&Robot.inRange(a)&&
            (active.steps.lastOrNull()?.q?.diff(a)?:1.0)>0.08){
            saveSample()
        }
    }
    fun clearTrail(){trail=emptyList();desired=emptyList();trailOrigin=Robot.forward(q).tip}
    fun lock(i:Int,link:Boolean){
        if(busy||sent!=null||dragging)return say("请停稳后操作")
        locks=if(link)locks.link(i) else locks.joint(i)
        selected=i;highlight=true
        if(live)syncLocked=q
        say((if(link)"臂段 " else "关节 ")+(i+1)+if((if(link)locks.links else locks.mask).has(i))" 已锁定" else " 已解锁")
    }
    fun beginDrag(start:Long=now()){
        if(wrist!=null)return hint("正在核对 J6 位置")
        if(busy||readOnce&&!live||!Robot.inRange(q)){
            if(!Robot.inRange(q))hint("请先点「回到限位」")
            return
        }
        dragging=true;inputTime=start;jog=null
    }
    private fun move(time:Long,only:Int?=null,request:(Q)->Q?){
        if(!dragging||busy)return
        val dt=time-inputTime
        if(dt<0||dt==0L&&!live)return
        inputTime=time
        if(!Robot.inRange(q))return hint("请先点「回到限位」")
        val a=if(live)jog?.target?:q.fit() else q.fit()
        val b=request(a)?:return
        if(!Robot.legal(b))hint("已限制在合法范围")
        if(live){
            val intent=jog?:Jog(a).also{jog=it}
            intent.set(b,only,now());goal=intent.target
        }else{
            val next=dragStep(a,b,dt,speed)
            guard(q,next,locks)?.let{return hint(it)}
            goal=next;update(next)
        }
    }
    private fun constrained(g:Robot.Grab)=hint(when{
        g.link==0&&g.local==O->"J1 中心固定，请拖旋转环"
        locks.mask and ((1 shl (g.link+1))-1)!=0->"锁定限制了移动，部分方向不可达"
        else->"当前方向受限，请调整视角或姿态"
    })
    fun follow(g:Robot.Grab,d:V,time:Long=now()){
        if(!dragging||busy||!d.length().isFinite())return
        if(live){
            if(!Robot.inRange(q))return hint("请先点「回到限位」")
            val intent=jog?:Jog(q.fit()).also{jog=it}
            if(intent.follow(g,d,locks.mask,now()))constrained(g)
            goal=intent.target
        }else move(time){a->
            val shift=d*(8.0/d.length().coerceAtLeast(8.0))
            val r=Robot.follow(a,g,shift,locks.mask)
            if(r.constrained)constrained(g)
            r.q
        }
    }
    fun drag(amount:Double,i:Int=selected,kind:Int=mode,dir:Int=axis,time:Long=now())=move(time,if(kind==0)i else null){a->
        if(!amount.isFinite()||amount==0.0)return@move null
        if(kind==0){
            if(locks.mask.has(i)){hint("J"+(i+1)+" 已锁定");return@move null}
            a.axis(i,a[i]+amount)
        }else{
            val v=xyz[dir]*amount.coerceIn(if(live)-48.0 else -8.0,if(live)48.0 else 8.0)
            Robot.ik(a,if(kind==1)v else O,if(kind==2)v else O,locks.mask)
                ?:run{hint("当前方向不可达，请调整姿态或锁定");null}
        }
    }
    fun finishDrag(){
        if(!dragging)return
        dragging=false;jog=null;goal=sent
        if(live){
            wrist?.release(now(),feedback.samples,feedback.pending)
            // Do not mistake a query already in flight for the post-release position.
            if(feedback.pending)resample=true else {readOnce=true;query(now())}
        }
    }
    fun setPresetHold(hold:Boolean){
        if(busy||dragging||sent!=null)return say("请等待当前操作结束")
        holdPresetWrist=hold
    }
    fun preset(home:Boolean,raw:Boolean=command,hold:Boolean=holdPresetWrist){
        val mode=Preset(home,hold,independentSpeed,feedback.presetReport&&refProfile)
        val b=mode.target(q)
        if(!Robot.legal(b))return say("J6 超出可保持范围，请核实位置")
        runSteps(listOf(Point(b,if(raw)10 else speed)),preset=mode)
    }
    fun jointTarget(target:Q,settings:List<Int>?){
        if(!Robot.legal(target))return say("目标超出关节范围")
        val independent=settings?.let{
            if(!independentSpeed||it.size!=6||it.any{v->v !in 1..100})return say("请核对主控及各轴速度")
            JointSpeeds(it)
        }
        runSteps(listOf(Point(target.rounded(),speed)),independent=independent)
    }
    fun exact(i:Int,value:Double){
        if(!value.isFinite())return say("请输入有效角度")
        if(!Robot.inRange(q))return say("请先点「回到限位」")
        val b=q.axis(i,value).fit()
        if(b[i]!=value)say("已调整为 "+b[i].f()+"°")
        runSteps(listOf(Point(b,speed)),exactAxis=i)
    }
    fun recover(){
        if(Robot.legal(q))return
        if(!Robot.canRecover(q))return say("请现场检查各关节零位")
        runSteps(listOf(Point(q.fit(),min(speed,10))),recovering=true)
    }
    fun terminal(raw:String){
        when(val s=raw.trim()){
            "!STOP"->stop()
            "#GETJPOS"->sync()
            "?status","?ping"->if(ready&&wire is Wifi){if(s=="?ping")heartbeat(true) else send(s)}else say("需要 Wi-Fi 连接")
            "!HOME","!RESET"->preset(s=="!HOME",true,hold=false)
            "!START"->enable()
            "!DISABLE"->disable()
            else->{
                val p=runCatching{
                    require(s.startsWith("&")&&s.length<=62)
                    val f=s.drop(1).split(",");require(f.size==7)
                    Point(f.take(6).map{it.toDouble()},f.last().toInt())
                }.getOrNull()?:return say("格式错误或不支持的命令")
                runSteps(listOf(p))
            }
        }
    }
    fun play(single:Int?=null){
        if(recording)record(false)
        if(active.archived)return say("旧轨迹只供查看和导出，请使用普通示教程序")
        if(single==null)runSteps(active.steps,repeating=cycle)
        else active.steps.getOrNull(single)?.let{runSteps(listOf(it.copy(waitMs=0,travelMs=0)),selectedPoint=single)}
    }
    private fun runSteps(steps:List<Point>,repeating:Boolean=false,recovering:Boolean=false,exactAxis:Int?=null,
                         selectedPoint:Int?=null,independent:JointSpeeds?=null,
                         preset:Preset?=null){
        if(busy||dragging||sent!=null||(!live&&readOnce))return say("请等待当前操作结束")
        if(steps.isEmpty())return say("请先添加点位")
        if(!recovering&&!Robot.inRange(q))return say("请先点「回到限位」")
        val start=q
        val fixed=locks
        if(steps.any{fixed.conflicts(start,it.q)})return say("与已锁定角度冲突，已取消")
        fun validate():String?{
            if(independent!=null)return independent.check(start,steps.single().q,fixed)
            var a=start
            for(p in steps){
                guard(a,p.q,fixed)?.let{return it}
                a=p.q
            }
            return if(repeating)guard(a,steps.first().q,fixed) else null
        }
        record(false);singleIndex=selectedPoint;cursor=selectedPoint?:0;running=true
        planning=viewModelScope.launch {
            val error=if(steps.size>8)withContext(Dispatchers.Default){validate()} else validate()
            if(error!=null){finishPlan();say(error);return@launch}
            desired=(listOf(start)+(independent?.knots(start,steps.single().q)?:steps.map{it.q})).map{Robot.forward(it).tip}
            plan=Motion(steps,repeating,waitForFeedback,recovering,exactAxis,independent,preset)
            val t=now()
            if(live){
                // Validate changing axes against a new measurement, never against a
                // position captured on a stale button tap. STOP cancels this intent.
                requiredSample=if(preset!=null)feedback.nextRequestedSample() else feedback.samples+1
                query(t)
            }else advance(t)
        }
    }
    private var saveJob:Job?=null
    private fun save(){
        val snapshot=programs
        saveJob?.cancel()
        saveJob=viewModelScope.launch{delay(if(recording)500 else 0);withContext(Dispatchers.IO){store.persist(snapshot)}}
    }
    fun select(i:Int){if(!busy&&!recording&&i in programs.indices)index=i}
    fun create(p:Program=Program("示教 "+(programs.size+1),emptyList())){
        if(busy||recording)return
        if(programs.size>=50)return say("最多保存 50 个程序")
        programs=programs+p;index=programs.lastIndex;save()
    }
    fun delete(){
        if(busy||recording)return
        val next=programs.filterIndexed{i,_->i!=index}
        index=0;programs=next.ifEmpty{listOf(Program("示教 01",emptyList()))};save()
    }
    fun edit(steps:List<Point> =active.steps,name:String=active.name){
        if(active.archived)return say("旧轨迹只读，请使用新的示教程序")
        if(busy||name.isBlank()||name.length>60)return say("请检查名称或运行状态")
        programs=programs.toMutableList().also{it[index]=active.copy(name=name,steps=steps)};save()
    }
    fun add()=saveSample(false)
    private fun saveSample(timed:Boolean=true){
        if(!Robot.inRange(q))return say("当前位置超出可发送范围")
        if(active.steps.size>=2000){
            recording=false;save();return say("已达 2000 点")
        }
        val t=now()
        val travel=if(timed)(t-lastRecord).coerceIn(0L,320L).toInt() else 0
        edit(active.steps+Point(q.fit(),speed,travelMs=travel));lastRecord=t
    }
    fun record(on:Boolean){
        if(on&&active.archived)return say("请选择普通程序进行录制")
        if(on&&busy)return
        if(recording==on)return
        if(on&&!Robot.inRange(q))return say("请先点「回到限位」")
        recording=on
        if(on)add() else {
            if(Robot.inRange(q)&&(active.steps.lastOrNull()?.q?.diff(q)?:0.0)>0.005)saveSample()
            save()
        }
    }
    fun transfer(uri:Uri,export:Boolean){
        val program=active
        viewModelScope.launch{
            try{
                val p=withContext(Dispatchers.IO){
                    if(export){
                        app.contentResolver.openOutputStream(uri,"wt")!!.use{it.write(program.json().toString(2).toByteArray())}
                        null
                    }else{
                        val data=app.contentResolver.openInputStream(uri)!!.use{input->
                            val out=java.io.ByteArrayOutputStream()
                            val buf=ByteArray(8192)
                            while(true){val n=input.read(buf);if(n<0)break;require(out.size()+n<=1500000);out.write(buf,0,n)}
                            out.toString("UTF-8")
                        }
                        Program.parse(JSONObject(data))
                    }
                }
                if(p!=null)create(p) else say("已导出 JSON")
            }catch(_:Exception){say("文件读写失败或程序格式无效")}
        }
    }
}
