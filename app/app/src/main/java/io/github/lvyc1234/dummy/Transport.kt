package io.github.lvyc1234.dummy

import android.app.PendingIntent
import android.content.*
import android.hardware.usb.*
import android.os.Build
import kotlinx.coroutines.*
import okhttp3.*
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.RequestBody.Companion.toRequestBody
import java.net.*
import java.security.*
import java.security.cert.*
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import javax.net.ssl.*

interface Wire {
    val label:String
    fun write(cmd:String):Boolean
    fun close()
}
class Notice(val reason:String,val authFailed:Boolean=false,val pinMismatch:Boolean=false):Exception(reason)
private class Pin(val expected:String):X509TrustManager {
    @Volatile var observed=""
    @Volatile var observedDer=""
    override fun getAcceptedIssuers()=emptyArray<X509Certificate>()
    override fun checkClientTrusted(chain:Array<X509Certificate>,type:String){throw CertificateException()}
    override fun checkServerTrusted(chain:Array<X509Certificate>,type:String) {
        val cert=chain.first()
        cert.checkValidity()
        val sha=MessageDigest.getInstance("SHA-256")
        val der=sha.digest(cert.encoded).joinToString(""){"%02x".format(it)}
        val spki=sha.digest(cert.publicKey.encoded).joinToString(""){"%02x".format(it)}
        observed=spki;observedDer=der
        if(expected.isEmpty())throw CertificateException("Inspection only")
        if(expected!=spki&&expected!=der)throw CertificateException("Certificate mismatch")
    }
    fun factory()=SSLContext.getInstance("TLS").apply{init(null,arrayOf<TrustManager>(this@Pin),null)}.socketFactory
}
// A public device certificate can supply the address on older non-advertising bridges.
// An endpoint is never reported as present on the strength of a local file alone.
private fun sanAddress(value:Any?):String?=when(value){
    is InetAddress->value.hostAddress?.substringBefore('%')
    is ByteArray->runCatching{InetAddress.getByAddress(value).hostAddress?.substringBefore('%')}.getOrNull()
    is String->value
    else->null
}
fun pairing(input:java.io.InputStream):Pair<String,String>{
    val cert=CertificateFactory.getInstance("X.509").generateCertificate(input) as X509Certificate
    cert.checkValidity()
    val names=cert.subjectAlternativeNames.orEmpty()
    val host=names.firstNotNullOfOrNull{row->if(row[0]==7)sanAddress(row.getOrNull(1))?.let(::canonicalHost) else null}
        ?:names.firstNotNullOfOrNull{row->if(row[0]==2)canonicalHost(row[1].toString()) else null}
        ?:throw Notice("证书没有可用局域网地址")
    val pin=MessageDigest.getInstance("SHA-256").digest(cert.publicKey.encoded).joinToString(""){"%02x".format(it)}
    return host to pin
}
private fun routes(ctx:Context,host:String):List<InetAddress> =
    if(host.endsWith(".local",true))LocalRoutes.resolve(ctx,host).takeIf{it.isNotEmpty()}
        ?:throw UnknownHostException(host)
    else Dns.SYSTEM.lookup(host)

internal fun connectionError(e:Throwable,port:Int):String{
    if(e is Notice)return e.reason
    val chain=generateSequence(e){it.cause}.take(8).toList()
    val detail=chain.joinToString(" "){it.message.orEmpty()}.uppercase()
    return when{
        chain.any{it is UnknownHostException}->"地址解析失败，请核对域名或 mDNS"
        chain.any{it is SSLPeerUnverifiedException}->"设备证书与访问地址不符，请核对地址"
        chain.any{it is CertificateException||it is SSLHandshakeException}->"TLS 校验失败，请核对设备指纹、证书和日期"
        chain.any{it is NoRouteToHostException}||"ENETUNREACH" in detail||"EHOSTUNREACH" in detail->
            "网络不可达，请检查手机的 IPv6 路由或网络连接"
        chain.any{it is SocketTimeoutException}||"ETIMEDOUT" in detail->"端口 $port 连接或响应超时，请核对端口及网络"
        chain.any{it is ConnectException}&&"REFUSED" in detail->"设备拒绝连接，请确认端口 $port 已开启"
        chain.any{it is SSLException}->"端口 $port 的 TLS 连接失败，请使用 HTTPS 端口"
        else->"连接端口 $port 失败，请检查设备和网络"
    }
}
fun inspect(ctx:Context,host:String,expected:String="",onPeer:(InetAddress)->Unit={}):String {
    val target=endpoint(host)?:throw Notice("请输入有效地址和 HTTPS 端口")
    val canonical=target.host
    var failure:Throwable?=null
    val wanted=normalizePin(expected)
    val candidates=routes(ctx,canonical)
    var mismatch=false
    // Inspect without sending credentials, including when the first address is offline.
    for(route in candidates.distinct().take(6)){
        val pin=Pin(wanted)
        var handshake=false
        try {
            Socket().use{tcp->
                tcp.connect(InetSocketAddress(route,target.port),5000)
                pin.factory().createSocket(tcp,canonical,target.port,true).use{
                    it.soTimeout=7000
                    (it as SSLSocket).startHandshake()
                    handshake=true
                }
            }
        } catch(e:java.io.IOException){
            failure=e
            // An unpinned inspection intentionally aborts after reading the certificate.
        }
        if(pin.observed.isEmpty())continue
        if(wanted.isNotEmpty()&&wanted!=pin.observed&&wanted!=pin.observedDer){mismatch=true;continue}
        if(wanted.isNotEmpty()&&!handshake)continue
        onPeer(route)
        return pin.observed
    }
    if(mismatch)throw Notice("设备指纹不符，请线下核对",pinMismatch=true)
    throw Notice(failure?.let{connectionError(it,target.port)}?:"无法读取设备证书，请检查网络、设备和日期")
}
// Position polls and targets are separate, tiny TLS frames. Do not hold the next
// frame until an ACK for the previous one arrives. No changes to TLS or pinning.
private object ImmediateSockets:javax.net.SocketFactory(){
    private fun Socket.immediate()=apply{tcpNoDelay=true}
    override fun createSocket()=Socket().immediate()
    override fun createSocket(h:String,p:Int)=Socket(h,p).immediate()
    override fun createSocket(h:InetAddress,p:Int)=Socket(h,p).immediate()
    override fun createSocket(h:String,p:Int,l:InetAddress,n:Int)=Socket(h,p,l,n).immediate()
    override fun createSocket(h:InetAddress,p:Int,l:InetAddress,n:Int)=Socket(h,p,l,n).immediate()
}
class Wifi internal constructor(address:String,fingerprint:String,dns:Dns,port:Int?=null,
    sockets:javax.net.SocketFactory=ImmediateSockets):Wire {
    constructor(ctx:Context,address:String,fingerprint:String):this(address,fingerprint,object:Dns{
        override fun lookup(hostname:String):List<InetAddress> = routes(ctx,hostname)
    })
    private val target=requireNotNull(endpoint(address)).let{if(port==null)it else it.copy(port=port)}
    val ip=target.key
    val securePort get()=target.port
    @Volatile var channelError="控制通道断开，请核对设备状态"
        private set
    override val label="Wi-Fi · $ip"
    private val pin=Pin(normalizePin(fingerprint))
    val verifiedSpki get()=pin.observed.takeIf{it.isNotEmpty()&&(it==pin.expected||pin.observedDer==pin.expected)}
    private val base="https://"+target.authority
    private val http=OkHttpClient.Builder().socketFactory(sockets).sslSocketFactory(pin.factory(),pin)
        .dns(dns)
        .connectTimeout(5,TimeUnit.SECONDS).readTimeout(20,TimeUnit.SECONDS)
        .followRedirects(false).followSslRedirects(false).retryOnConnectionFailure(true)
        .proxy(Proxy.NO_PROXY).build()
    @Volatile private var cookie=""
    @Volatile private var ws:WebSocket?=null
    @Volatile private var closed=false
    @Volatile var network:NetworkSummary?=null
        private set
    private fun req(path:String)=Request.Builder().url(base+path).header("Origin",base).apply{
        if(cookie.isNotEmpty())header("Cookie",cookie)
    }
    private fun post(path:String,body:String) {
        // Permit another IP only during connection setup. Never replay a sent POST.
        requestPost(path,body.toByteArray(),null,false)
    }
    @Volatile var trial=false
        private set
    fun systemInfo():BridgeInfo{
        http.newCall(req("/api/system").get().build()).execute().use{r->
            if(r.code!=200)throw Notice(if(r.code==404)"请先用 USB 安装支持 OTA 的固件" else "无法读取固件状态，请重新登录")
            return BridgeInfo.parse(r.peekBody(2048).string())
        }
    }
    internal fun service(path:String,data:ByteArray=byteArrayOf(),offset:Int?=null){
        if(closed)throw Notice("连接已关闭")
        requestPost("/api/"+path,data,offset,true)
    }
    // The STM32 bootloader can take 15 seconds to erase after a USB/UART reboot.
    // Keep the same pinned TLS client, session and origin, with no replay on error.
    // Allow DNS route fallback before any bytes are sent. All POST bodies are one-shot.
    private val refHttp by lazy { http.newBuilder()
        .readTimeout(45,TimeUnit.SECONDS).callTimeout(50,TimeUnit.SECONDS).build() }
    internal fun refInfo():RefInfo {
        if(closed||cookie.isEmpty())throw Notice("请重新登录")
        val request=req("/api/ref").get().build()
        val call=refHttp.newCall(request)
        call.timeout().timeout(6,TimeUnit.SECONDS)
        call.execute().use { r->
            if(r.code!=200)refHttpError(r.code)
            return RefInfo.fromWifi(r.peekBody(1024).string())
        }
    }
    private fun refHttpError(code:Int):Nothing=when(code){
        401->throw Notice("会话已过期，请重新登录核对主控状态")
        403->throw Notice("升级来源校验失败，请检查域名和端口")
        404->throw Notice("请先将 ESP32 更新至支持主控维护的版本")
        409->throw Notice("设备忙或版本不符，请停稳并失能后刷新")
        400->throw Notice("主控升级包、偏移或完整性校验失败")
        408->throw Notice("主控上传超时，请刷新核对")
        502,503->throw java.io.IOException("REF1 unavailable")
        else->throw Notice("主控维护请求失败，HTTP "+code)
    }
    private fun requestPost(path:String,body:ByteArray,offset:Int?,service:Boolean){
        val raw=body.toRequestBody((if(service)"application/octet-stream" else "text/plain").toMediaType())
        val single=object:RequestBody(){
            override fun isOneShot()=true
            override fun contentType()=raw.contentType()
            override fun contentLength()=raw.contentLength()
            override fun writeTo(sink:okio.BufferedSink)=raw.writeTo(sink)
        }
        val request=req(path).apply{
            if(service)header("X-Arm-Safe","isolated")
            if(offset!=null)header("X-Offset",offset.toString())
        }.post(single).build()
        val ref=path.startsWith("/api/ref/")
        (if(ref)refHttp else http).newCall(request).execute().use { r->
            if(ref){
                if(r.code!=200)refHttpError(r.code)
                val expected=when(path){
                    "/api/ref/start"->"ready"
                    "/api/ref/chunk"->"ok"
                    "/api/ref/rollback","/api/ref/finish"->"restarting"
                    "/api/ref/abort"->"aborted"
                    else->throw Notice("未知主控维护操作")
                }
                if(r.peekBody(64).string().trim()!=expected)throw java.io.IOException("Unexpected REF1 reply")
            }
            if(r.code!=200)throw Notice(when(r.code){
                401->if(path=="/login")"用户名或密码错误，请重新登录" else "会话已过期"
                400->"校验失败，请检查文件或 Wi-Fi 配置"
                408->"升级超时，未切换固件"
                403->"来源校验失败，请核对域名和 HTTPS 端口"
                409->"设备维护中或旧版控制通道占用，请稍后再试"
                429->"尝试过多，请稍后再试"
                else->"设备返回 HTTP "+r.code
            },r.code==401&&path=="/login")
            if(path=="/login"||path=="/api/resume"){
                cookie=r.headers("Set-Cookie").map{it.substringBefore(";")}.firstOrNull{
                    it.matches(Regex("__Host-arm=[A-Fa-f0-9]{64}"))
                }?:throw Notice("未取得有效会话")
            }
        }
    }
    fun login(user:String,password:String,ready:()->Unit,rx:(String)->Unit,lost:()->Unit) {
        require(endpoint(ip)==target&&validField(user)&&validField(password)&&pin.expected.length==64)
        post("/login","$user\n$password")
        if(closed){logout();return}
        openChannel(ready,rx,lost)
    }
    fun savePorts(ports:ExtraPorts):Boolean{
        val data=ports.body()
        val body=object:RequestBody(){
            override fun isOneShot()=true
            override fun contentType()="text/plain".toMediaType()
            override fun contentLength()=data.size.toLong()
            override fun writeTo(sink:okio.BufferedSink){sink.write(data)}
        }
        val request=req("/ports").header("X-Arm-Safe","isolated").post(body).build()
        http.newCall(request).execute().use{r->
            if(r.code!=200)throw Notice(if(r.code==401)"会话已失效" else "端口保存失败，HTTP "+r.code)
            val text=r.peekBody(100).string().trim()
            if(text=="unchanged")return false
            if(!text.startsWith("saved"))throw Notice("请重新连接核对端口")
            cookie=""
            return true
        }
    }
    fun retireSocket(){
        generation.incrementAndGet()
        ws?.cancel(); ws=null
        http.connectionPool.evictAll()
    }
    private val generation=AtomicInteger()
    fun openChannel(ready:()->Unit,rx:(String)->Unit,lost:()->Unit) {
        val serial=generation.incrementAndGet()
        fun current()=!closed&&generation.get()==serial
        // Reuse the login connection before upgrading it. A v2 bridge can
        // return 404, and optional metadata must never block a valid login.
        network=runCatching{
            val call=http.newCall(req("/api/network").get().build())
            call.timeout().timeout(3,TimeUnit.SECONDS)
            call.execute().use{r->
                if(r.code==200){
                    val body=r.peekBody(4096L).string()
                    trial=org.json.JSONObject(body).optBoolean("trial")
                    networkSummary(body)
                } else null
            }
        }.getOrNull()
        if(closed){logout();return}
        ws=http.newWebSocket(req("/ws").build(),object:WebSocketListener(){
            override fun onOpen(webSocket:WebSocket,response:Response){
                if(!current())webSocket.cancel() else ready()
            }
            override fun onMessage(webSocket:WebSocket,text:String){if(current())rx(text)}
            override fun onFailure(webSocket:WebSocket,t:Throwable,response:Response?){
                if(!current())return
                channelError=when(response?.code){
                    401->"会话失效，可能已在其他端登录"
                    403->"WSS 来源校验失败，请核对地址和端口"
                    409->"此会话已建立控制连接"
                    else->connectionError(t,securePort)
                }
                lost()
            }
            override fun onClosing(webSocket:WebSocket,code:Int,reason:String){
                if(current()&&code==4001){
                    channelError="其他控制端已登录，本端已退出，请核实现场状态"
                    cookie=""
                    generation.incrementAndGet()
                    webSocket.close(1000,null)
                    lost()
                }else{webSocket.close(1000,null);if(current())lost()}
            }
        })
    }
    fun account(old:String,user:String,password:String){
        require(validField(old)&&validField(user)&&(password.isEmpty()||validField(password)))
        post("/account","$old\n$user\n$password")
        cookie=""
    }
    fun logout(){if(cookie.isNotEmpty())runCatching{post("/logout","")};cookie=""}
    override fun write(cmd:String)=!closed && ws?.send(cmd+"\n")==true
    override fun close(){closed=true;ws?.close(1000,null)}
}
class Cable(private val ctx:Context,private val scope:CoroutineScope,
    private val expectedSerial:String?=null):Wire {
    override val label="USB · REF CDC"
    private val usb=ctx.getSystemService(UsbManager::class.java)
    @Volatile private var conn:UsbDeviceConnection?=null
    @Volatile private var closed=false
    private var job:Job?=null
    private var receiver:BroadcastReceiver?=null
    private val tx=kotlinx.coroutines.channels.Channel<String>(4)
    @Volatile private var stopPending=false
    @Volatile private var nativeInterface:UsbInterface?=null
    private val maintenance=AtomicBoolean(false)
    private val interruption=AtomicInteger(0)
    @Volatile internal var refSerial:String?=null
        private set
    fun start(ready:()->Unit,rx:(String)->Unit,lost:()->Unit){
        val dev=usb.deviceList.values.singleOrNull{it.vendorId==0x1209&&it.productId==0x0d32}
            ?:throw Notice("请通过 OTG 连接一台 REF 的 USB CDC 口")
        val action=ctx.packageName+".USB_PERMISSION."+dev.deviceId
        fun open(){
            job=scope.launch(Dispatchers.IO){
                try{
                    val descriptor=runCatching{dev.serialNumber}.getOrNull()
                    val all=List(dev.interfaceCount){dev.getInterface(it)}
                    val data=all.first{it.interfaceClass==UsbConstants.USB_CLASS_CDC_DATA}
                    val ctrl=all.first{it.interfaceClass==UsbConstants.USB_CLASS_COMM}
                    val ends=List(data.endpointCount){data.getEndpoint(it)}
                    val input=ends.first{it.address==0x81}
                    val output=ends.first{it.address==1}
                    val c=checkNotNull(usb.openDevice(dev))
                    conn=c
                    try{
                        // Verify the live handle as well as Android's cached USB descriptor.
                        refSerial=refUid(descriptor,runCatching{c.serial}.getOrNull())
                        if(expectedSerial!=null && refSerial!=expectedSerial)throw Notice("主控序列号不匹配")
                        check(c.claimInterface(ctrl,true)&&c.claimInterface(data,true))
                        val setup=byteArrayOf(0,0xc2.toByte(),1,0,0,0,8)
                        check(c.controlTransfer(0x21,0x20,0,ctrl.id,setup,7,500)==7)
                        c.controlTransfer(0x21,0x22,3,ctrl.id,null,0,500)
                        // REF's native interface advertises class 0, subclass 1.
                        // Leave it unclaimed for normal CDC operation.
                        nativeInterface=all.singleOrNull{it.id==2 && it.alternateSetting==0 &&
                            it.interfaceClass==0 && it.interfaceSubclass==1 && it.interfaceProtocol==0}
                        val buf=ByteArray(512)
                        if(!closed)ready()
                        while(isActive&&!closed){
                            tx.tryReceive().getOrNull()?.let{
                                val b=(it+"\n").toByteArray()
                                check(c.bulkTransfer(output,b,b.size,250)==b.size)
                                if(it=="!STOP")stopPending=false
                            }
                            val n=c.bulkTransfer(input,buf,buf.size,12)
                            if(n>0)rx(String(buf,0,n,Charsets.US_ASCII))
                        }
                    }finally{
                        // Closing a USB session can cancel the read loop before it drains STOP.
                        if(stopPending){
                            val b="!STOP\n".toByteArray()
                            runCatching{c.bulkTransfer(output,b,b.size,250)}
                        }
                        nativeInterface=null;conn=null;c.close()
                    }
                }catch(_:Exception){if(!closed)lost()}
            }
        }
        val r=object:BroadcastReceiver(){
            override fun onReceive(context:Context,intent:Intent){
                if(closed)return
                when(intent.action){
                    action->if(usb.hasPermission(dev)){if(job==null)open()} else lost()
                    UsbManager.ACTION_USB_DEVICE_DETACHED->if(!usb.deviceList.containsKey(dev.deviceName))lost()
                }
            }
        }
        val filter=IntentFilter(action).apply{addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)}
        if(Build.VERSION.SDK_INT>=33)ctx.registerReceiver(r,filter,Context.RECEIVER_NOT_EXPORTED)
        else ctx.registerReceiver(r,filter)
        receiver=r
        if(usb.hasPermission(dev))open() else usb.requestPermission(dev,PendingIntent.getBroadcast(
            ctx,dev.deviceId,Intent(action).setPackage(ctx.packageName),PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT))
    }
    suspend fun applyHomeOffset(){
        val epoch=interruption.get()
        if(!maintenance.compareAndSet(false,true))throw Notice("正在处理零位请求")
        try{
            withContext(Dispatchers.IO){
                val c=conn?:throw Notice("主控 USB 未连接")
                val iface=nativeInterface?:throw Notice("未找到 REF USB Fibre 接口")
                val ends=List(iface.endpointCount){iface.getEndpoint(it)}
                fun bulk(address:Int)=ends.singleOrNull{it.address==address &&
                    it.type==UsbConstants.USB_ENDPOINT_XFER_BULK && it.maxPacketSize==64}
                    ?:throw Notice("主控不支持 REF USB Fibre 端点")
                val output=bulk(0x03)
                val input=bulk(0x83)
                val deadline=android.os.SystemClock.elapsedRealtime()+30000
                fun checkReady(){
                    ensureActive()
                    check(!closed && conn===c && !stopPending && epoch==interruption.get())
                    check(android.os.SystemClock.elapsedRealtime()<deadline)
                }
                checkReady()
                if(!c.claimInterface(iface,false))throw Notice("USB Fibre 接口被占用，未发送零位指令")
                try{
                    val reply=ByteArray(64)
                    FibreHome { request->
                        checkReady()
                        check(c.bulkTransfer(output,request,request.size,300)==request.size)
                        checkReady()
                        val count=c.bulkTransfer(input,reply,reply.size,500)
                        check(count>=2)
                        reply.copyOf(count)
                    }.applyHomeOffset()
                }finally{
                    runCatching{c.releaseInterface(iface)}
                }
            }
        }catch(e:CancellationException){throw e}
        catch(e:Notice){throw e}
        catch(_:Exception){throw Notice("USB Fibre 连接失败，未发送零位指令")}
        finally{maintenance.set(false)}
    }
    override fun write(cmd:String):Boolean {
        // CDC keeps its own I/O loop. STOP and DISABLE never wait behind a
        // descriptor transfer, and invalidate any remaining native packets.
        if(cmd=="!STOP"||cmd=="!DISABLE")interruption.incrementAndGet()
        else if(maintenance.get())return false
        if(cmd=="!STOP"){stopPending=true;while(tx.tryReceive().isSuccess)Unit}
        return !closed&&conn!=null&&tx.trySend(cmd).isSuccess
    }
    override fun close(){closed=true;job?.cancel();receiver?.let{runCatching{ctx.unregisterReceiver(it)}};receiver=null}
    internal suspend fun release(){close();job?.join()}
}

