package io.github.lvyc1234.dummy

import java.io.IOException
import kotlinx.coroutines.*

/** One exclusive writer. STATUS is the only operation that may be retried. */
internal interface RefLink {
    val blockSize:Int
    suspend fun read():RefInfo
    suspend fun enter(before:RefInfo) {}
    suspend fun start(image:RefImage)
    suspend fun chunk(offset:Int,data:ByteArray)
    suspend fun commit(rollback:Boolean)
    suspend fun abort()
    suspend fun afterCommit() {}
}

internal class RefWifi(private val wire:Wifi):RefLink {
    override val blockSize=4096
    override suspend fun read()=withContext(Dispatchers.IO){wire.refInfo()}
    private suspend fun post(path:String,bytes:ByteArray=byteArrayOf(),offset:Int?=null)=
        withContext(Dispatchers.IO){wire.service("ref/"+path,bytes,offset)}
    override suspend fun start(image:RefImage)=post("start",image.header)
    override suspend fun chunk(offset:Int,data:ByteArray)=post("chunk",data,offset)
    override suspend fun commit(rollback:Boolean)=post(if(rollback)"rollback" else "finish")
    override suspend fun abort()=post("abort")
    override suspend fun afterCommit()=delay(1500)
}

internal suspend fun RefLink.waitForStatus(ms:Long,predicate:(RefInfo)->Boolean):RefInfo {
    return withTimeoutOrNull(ms) {
        var reached:RefInfo?=null
        while (reached==null) {
            val status=try{read()}catch(_:IOException){null}
            if (status!=null && predicate(status)) reached=status
            else delay(250)
        }
        reached
    } ?: throw Notice("等待主控超时，请保持动力隔离，重新连接核对版本和槽位")
}

internal suspend fun updateRef(link:RefLink,shown:RefInfo,packageFile:RefFirmware?,
                               report:(String,Int,Boolean)->Unit):RefInfo {
    report("核对当前主控版本和槽位…",0,false)
    val before=link.read()
    if (!before.canInstall || !before.sameSource(shown)) throw Notice("主控状态已变化，请重新读取")
    val rollback=packageFile==null
    if (rollback && !before.canRollback) throw Notice("没有可回退的主控版本")
    val image=packageFile?.forDevice(before)
    val target=packageFile?.version ?: before.previous
    report("进入引导程序，准备 "+before.inactive+" 槽…",0,false)
    link.enter(before)
    if (image!=null) {
        var writing=false
        try {
            currentCoroutineContext().ensureActive()
            report("正在校验签名并擦除备用槽…",0,false)
            link.start(image)
            writing=true
            val bytes=image.payload
            var percent=-1
            for (offset in bytes.indices step link.blockSize) {
                currentCoroutineContext().ensureActive()
                val end=minOf(bytes.size,offset+link.blockSize)
                link.chunk(offset,bytes.copyOfRange(offset,end))
                val next=end*100/bytes.size
                if (next!=percent) {
                    percent=next
                    report("已写入 "+before.inactive+" 槽 · "+percent+"%",percent,false)
                }
            }
            currentCoroutineContext().ensureActive()
        } catch (e:Exception) {
            // Do not abort on an explicit rejection of START, which might be
            // someone else's active maintenance session.
            if (writing || e is IOException || e is CancellationException)
                withContext(NonCancellable){runCatching{link.abort()}}
            throw e
        }
    }
    currentCoroutineContext().ensureActive()
    report("主控校验并重启，等待自检…",100,true)
    try {
        link.commit(rollback)
    } catch (_:IOException) {
        // Could already be booting the new firmware. Never replay FINISH or ROLLBACK.
        report("未收到最终应答，仅查询启动结果…",100,true)
    }
    link.afterCommit()
    val after=link.waitForStatus(65000){it.valid || it.state=="recovery"}
    if (!after.confirms(before,target,rollback)) {
        val failure=when {
            after.reason==1->"主控已自动回退"
            after.state=="recovery"->"主控进入恢复模式"
            else->"主控启动结果与预期不符"
        }
        throw Notice(failure+"，当前 "+after.slot+" 槽 "+after.version+"，请保持动力隔离")
    }
    return after
}

private const val DIGITS="0123456789abcdef"
internal fun refHex(data:ByteArray):String=buildString(data.size*2) {
    for (b in data) {
        append(DIGITS[(b.toInt() ushr 4) and 15])
        append(DIGITS[b.toInt() and 15])
    }
}

/** USB CDC framing is separate from enumeration to allow offline protocol tests. */
internal abstract class RefSerial:RefLink {
    override val blockSize=512
    protected abstract suspend fun exchange(line:String,timeoutMs:Long):String
    protected abstract suspend fun detach()
    private suspend fun command(line:String,ms:Long):String {
        val answer=exchange(line,ms)
        if(answer.startsWith("REF1 ERR ")) {
            if (answer=="REF1 ERR BUSY") throw Notice("请停稳并失能后再操作")
            throw Notice("主控拒绝升级，"+answer.take(64))
        }
        return answer
    }
    private suspend fun expect(line:String,ms:Long,expected:String) {
        if(command(line,ms)!=expected) throw IOException("Unexpected REF1 response")
    }
    override suspend fun read()=RefInfo.fromUsb(command("?REF",500))
    override suspend fun enter(before:RefInfo) {
        when (command("!REF UPDATE ISOLATED",2000)) {
            "REF1 REBOOT"->{detach();delay(650)}
            "REF1 READY"->Unit
            else->throw Notice("主控未接受维护请求")
        }
        val boot=waitForStatus(30000){it.inBoot}
        if (!before.sameSource(boot)) throw Notice("USB 重连后槽位或版本变化，已停止")
    }
    override suspend fun start(image:RefImage)=expect("REF1 START "+refHex(image.header),15000,"REF1 READY")
    override suspend fun chunk(offset:Int,data:ByteArray) {
        require(offset>=0 && data.size in 1..blockSize && offset<=REF_CAPACITY-data.size)
        expect("REF1 DATA "+offset+" "+refHex(data),3000,"REF1 OK "+(offset+data.size))
    }
    override suspend fun abort()=expect("REF1 ABORT",2000,"REF1 ABORTED")
    override suspend fun commit(rollback:Boolean)=
        expect(if(rollback)"REF1 ROLLBACK" else "REF1 FINISH",10000,"REF1 REBOOT")
    override suspend fun afterCommit(){detach();delay(750)}
}
