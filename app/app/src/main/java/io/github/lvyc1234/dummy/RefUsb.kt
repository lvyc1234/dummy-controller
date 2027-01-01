package io.github.lvyc1234.dummy

import android.content.Context
import android.hardware.usb.UsbManager
import kotlinx.coroutines.*
import kotlinx.coroutines.channels.Channel
import java.io.IOException

internal fun refUid(descriptor:String?,live:String?):String? {
    val ids=listOfNotNull(descriptor,live).map{it.uppercase()}.distinct()
    return ids.singleOrNull()?.takeIf{it.matches(Regex("[0-9A-F]{12}"))}
}

/** Runs on Main. Cable owns CDC endpoints and does all bulk transfers on IO. */
internal class RefUsb(private val context:Context,private val scope:CoroutineScope,
                      private val uid:String,private val permission:(Boolean)->Unit,
                      private val foreground:()->Boolean):RefSerial() {
    private val usb=context.getSystemService(UsbManager::class.java)
    private class Session(val cable:Cable) {
        val opened=CompletableDeferred<Boolean>()
        val lines=Channel<String>(8)
        val parser=Lines()
        fun lost(){opened.complete(false);lines.close()}
    }
    private var active:Session?=null

    private suspend fun open():Session {
        active?.let{return it}
        val devs=usb.deviceList.values.filter{it.vendorId==0x1209 && it.productId==0x0d32}
        if(devs.isEmpty())throw IOException("Waiting for USB")
        if(devs.size!=1)throw Notice("请只连接一台 REF 主控")
        val dev=devs.single()
        val next=Session(Cable(context,scope,uid))
        active=next
        val request=!usb.hasPermission(dev)
        if(request)permission(true)
        try {
            // start() rechecks VID/PID and verifies the USB serial *before*
            // claiming CDC, including on every boot/application re-enumeration.
            next.cable.start({next.opened.complete(true)},{text->
                next.parser.accept(text) { line->
                    if(line.startsWith("REF1 ") && next.lines.trySend(line).isFailure)next.lost()
                }
            },next::lost)
            val ready=withTimeoutOrNull(25000){next.opened.await()}
                ?:throw Notice("USB 授权超时，请检查主控状态")
            if(!ready){
                if(!usb.deviceList.containsKey(dev.deviceName))throw IOException("USB detached")
                if(!usb.hasPermission(dev))throw Notice("未取得主控 USB 权限")
                if(next.cable.refSerial!=uid)throw Notice("主控 USB 序列号变化，已停止")
                throw IOException("USB not ready")
            }
            if(request)withTimeoutOrNull(4000){while(!foreground())delay(50);true}
                ?:throw Notice("请回到前台后检查主控版本")
            return next
        } finally {
            if(request)permission(false)
        }
    }

    public override suspend fun detach(){
        val old=active
        active=null
        old?.lost()
        withContext(NonCancellable){old?.cable?.release()}
    }

    override suspend fun exchange(line:String,timeoutMs:Long):String {
        if(line=="REF1 ABORT" && active==null)throw IOException("USB session ended")
        try {
            val session=open()
            if(session.lines.tryReceive().isSuccess)throw IOException("Unexpected stale REF1 response")
            if(!session.cable.write(line))throw IOException("USB unavailable")
            return withTimeoutOrNull(timeoutMs){session.lines.receiveCatching().getOrNull()}
                ?:throw IOException("Missing REF1 response")
        } catch (e:IOException) {
            // Never reconnect to resume a write. Only status polls may reopen.
            if(line=="?REF")detach()
            throw e
        }
    }
}
