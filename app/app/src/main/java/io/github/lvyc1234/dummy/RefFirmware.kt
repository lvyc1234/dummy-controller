package io.github.lvyc1234.dummy

import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.io.InputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.MessageDigest

internal const val REF_CAPACITY = 392704
private const val HEADER = 160
private const val BOARD = "DUMMY-F405RG"
internal const val REF_SIGNING_KEY = "64df0799a4b2c907183a26699cdf568222778f08d7608f0224aab2a1e36056d6"+
    "ed71912afd43fc6f2beece407acf33907db0c3ff6b5e72c890f681a7c55d4a28"

internal fun refVersion(value:String):Int {
    if (!value.matches(Regex("""(0|[1-9][0-9]{0,2})(\.(0|[1-9][0-9]{0,2})){2}""")))
        throw Notice("主控固件版本格式无效")
    return value.split('.').fold(0){a,b->a*1000+b.toInt()}
}

internal data class RefInfo(
    val slot:String, val version:String, val previous:String, val state:String,
    val valid:Boolean, val reason:Int
) {
    init {
        if (slot !in setOf("A","B") || reason !in 0..2 ||
            state !in setOf("idle","checking","boot","upload","recovery") ||
            valid != (state=="idle" && version!="0.0.0") ||
            (refVersion(version)==0 && (slot!="B" || state !in setOf("recovery","upload"))) ||
            (previous.isNotEmpty() && refVersion(previous)==0)) throw Notice("主控状态数据无效")
    }
    val inactive get() = if (slot=="A") "B" else "A"
    val canInstall get() = valid || inBoot
    val inBoot get() = state=="boot" || state=="recovery"
    val canRollback get() = (valid || state=="boot") && previous.isNotEmpty()
    fun sameSource(other:RefInfo) = slot==other.slot && version==other.version && previous==other.previous
    fun confirms(before:RefInfo,target:String,rollback:Boolean) = valid && state=="idle" &&
        slot==before.inactive && version==target && reason==(if (rollback) 2 else 0)
    companion object {
        fun fromUsb(line:String):RefInfo {
            val fields=line.trim().split(' ')
            if (fields.size!=6 || fields[0]!="REF1" || fields[5] !in setOf("0","1","2"))
                throw Notice("未识别主控升级协议")
            return RefInfo(fields[1],fields[2],fields[3].takeUnless{it=="-"}.orEmpty(),
                fields[4],fields[4]=="idle",fields[5].toIntOrNull()?:-1)
        }
        fun fromWifi(body:String):RefInfo = with(JSONObject(body)) {
            if (getString("model")!=BOARD || getInt("capacity")!=REF_CAPACITY ||
                getInt("written") !in 0..REF_CAPACITY) throw Notice("主控型号或分区不匹配")
            RefInfo(getString("slot"),getString("version"),getString("previous"),
                getString("state"),getBoolean("valid"),getInt("reason"))
        }
    }
}

internal data class RefImage(val header:ByteArray,val payload:ByteArray)
internal class RefFirmware private constructor(val version:String, private val a:RefImage, private val b:RefImage) {
    fun forDevice(info:RefInfo):RefImage {
        if (!info.canInstall) throw Notice("请等待主控自检或其他升级结束")
        if (refVersion(version)<=refVersion(info.version)) throw Notice("仅接受更高版本，降级请使用回退")
        return if (info.slot=="A") b else a
    }
    companion object {
        fun read(input:InputStream):RefFirmware {
            val out=ByteArrayOutputStream()
            val buf=ByteArray(8192)
            while (true) {
                val n=input.read(buf)
                if (n<0) break
                if (n==0 || out.size()+n>2*(REF_CAPACITY+HEADER)) throw Notice("主控升级包过大或读取中断")
                out.write(buf,0,n)
            }
            return parse(out.toByteArray(),REF_SIGNING_KEY)
        }

        internal fun parse(bytes:ByteArray,key:String):RefFirmware {
            val view=ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
            var pos=0
            var version=""
            fun invalid():Nothing = throw Notice("请选择 STM32F405RG 签名双槽 .bin，不能使用首刷镜像或 ESP32 包")
            fun image(base:Int):RefImage {
                if (bytes.size-pos<HEADER) invalid()
                fun text(offset:Int,length:Int) = String(bytes,pos+offset,length,Charsets.US_ASCII).trimEnd('\u0000')
                val v=text(24,16)
                val size=view.getInt(pos+44)
                if (text(0,8)!="DMYREF01" || text(8,16)!=BOARD || view.getInt(pos+40)!=base ||
                    size !in 4096..REF_CAPACITY || bytes.size-pos-HEADER<size ||
                    view.getInt(pos+48)!=refVersion(v) || v=="0.0.0" || (version.isNotEmpty() && version!=v) ||
                    view.getInt(pos+52)!=0 || view.getLong(pos+88)!=0L) invalid()
                val header=bytes.copyOfRange(pos,pos+HEADER)
                checkP256Header(header,key)
                pos+=HEADER
                val sp=view.getInt(pos)
                val reset=view.getInt(pos+4)
                if (sp !in 0x20000001..0x20020000 || (sp and 7)!=0 || (reset and 1)==0 ||
                    (reset and -2) !in (base+0x188) until (base+size)) invalid()
                val payload=bytes.copyOfRange(pos,pos+size)
                val digest=MessageDigest.getInstance("SHA-256").digest(payload)
                if (!MessageDigest.isEqual(header.copyOfRange(56,88),digest)) throw Notice("主控镜像 SHA-256 不符")
                version=v
                pos+=size
                return RefImage(header,payload)
            }
            val first=image(0x08020000)
            val second=image(0x08080000)
            if (pos!=bytes.size) invalid()
            return RefFirmware(version,first,second)
        }
    }
}
