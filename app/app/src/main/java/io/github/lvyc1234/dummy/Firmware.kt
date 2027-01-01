package io.github.lvyc1234.dummy

import java.io.InputStream
import java.io.ByteArrayOutputStream
import java.math.BigInteger
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.KeyFactory
import java.security.MessageDigest
import java.security.Signature
import java.security.spec.X509EncodedKeySpec
import org.json.JSONObject

data class BridgeInfo(val version:String, val boot:Long, val slot:String, val previous:String,
    val valid:Boolean, val state:String, val trial:Int, val flash:Int, val capacity:Int,
    val heap:Int, val free:Int, val minimum:Int, val rolledBack:Boolean=false) {
    fun confirms(before:BridgeInfo,target:String)=valid&&state=="idle"&&version==target&&boot!=before.boot&&slot!=before.slot
    companion object {
        fun parse(body:String):BridgeInfo = with(JSONObject(body)){
            require(getString("model")=="DUMMY-V2-PICO-D4")
            BridgeInfo(getString("version"),getLong("boot"),getString("slot"),getString("previous"),
                getBoolean("valid"),getString("state"),getInt("trial"),getInt("flash"),getInt("capacity"),
                getInt("heap"),getInt("free"),getInt("minimum"),optBoolean("rolledBack")).also{
                require(it.slot in listOf("ota_0","ota_1") && it.capacity in 65536..0x1e0000 && it.trial in 0..180)
            }
        }
    }
}
internal fun versionCodeOf(v:String):Long{
    if(!v.matches(Regex("""(0|[1-9]\d{0,3})(\.(0|[1-9]\d{0,3})){2}""")))throw Notice("固件版本格式无效")
    return v.split('.').fold(0L){n,x->n*10000+x.toLong()}
}
internal fun checkRelease(data:ByteArray){
    checkP256Header(data,"7d816bab5080f86669b8bca3fd13cea2904299ae851c3b9392d5aaeb4a30d0c08be17c0003ceb8f746ba322271f3c8342d9318c9d0d93538ad86c2eb95f05fb2")
}
internal fun checkP256Header(data:ByteArray,publicXY:String){
    // X.509 SubjectPublicKeyInfo, ECDSA P-256. Convert the two fixed-width signatures to ASN.1 DER.
    val spki="3059301306072a8648ce3d020106082a8648ce3d03010703420004"+publicXY
    val key=KeyFactory.getInstance("EC").generatePublic(X509EncodedKeySpec(spki.chunked(2).map{it.toInt(16).toByte()}.toByteArray()))
    fun integer(offset:Int):ByteArray{
        val bytes=BigInteger(1,data.copyOfRange(offset,offset+32)).toByteArray()
        return byteArrayOf(2,bytes.size.toByte())+bytes
    }
    val rs=integer(96)+integer(128)
    val valid=Signature.getInstance("SHA256withECDSA").run{
        initVerify(key);update(data,0,96)
        verify(byteArrayOf(48,rs.size.toByte())+rs)
    }
    if(!valid)throw Notice("固件发布签名无效")
}
internal class Firmware private constructor(val version:String,val data:ByteArray){
    companion object {
        fun read(input:InputStream,info:BridgeInfo):Firmware{
            val buf=ByteArray(8192)
            val out=ByteArrayOutputStream()
            while(true){
                val n=input.read(buf)
                if(n<0)break
                if(n==0||n+out.size()>info.capacity+160)throw Notice("文件为空或超过备用分区容量")
                out.write(buf,0,n)
            }
            val data=out.toByteArray()
            fun text(start:Int,count:Int)=String(data,start,count,Charsets.US_ASCII).trimEnd('\u0000')
            val view=ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN)
            if(data.size<65696||text(0,8)!="DUMMYAB1"||text(8,16)!="DUMMY-V2-PICO-D4"||
                view.getInt(56)!=data.size-160||view.getInt(60)!=1)throw Notice("请选择 Dummy V2 签名 OTA .bin，不能使用 USB 镜像")
            val version=text(24,32)
            if(versionCodeOf(version)<=versionCodeOf(info.version))throw Notice("只能上传更新版本，降级请使用回退")
            val hash=MessageDigest.getInstance("SHA-256").apply{update(data,160,data.size-160)}.digest()
            if(!MessageDigest.isEqual(data.copyOfRange(64,96),hash))throw Notice("文件损坏，SHA-256 校验失败")
            checkRelease(data)
            return Firmware(version,data)
        }
    }
}
internal fun wifiData(ssid:String,password:String):ByteArray {
    if(ssid.toByteArray().size !in 1..32||password.toByteArray().size !in 8..63||
        (ssid+password).any{it in "\n\r\u0000"})throw Notice("网络名称 1–32 字节，密码 8–63 字节")
    return (ssid+"\n"+password).toByteArray()
}
