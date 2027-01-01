package io.github.lvyc1234.dummy

import kotlinx.coroutines.CancellationException
import org.json.JSONArray
import org.json.JSONObject
import org.json.JSONTokener
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder

// REF native USB packets have no UART framing. Limit this API to the one
// maintenance operation: callers cannot pass arbitrary endpoints or arguments.
internal class FibreHome(private val exchange:(ByteArray)->ByteArray) {
    private var sequence=0
    private var attempted=false

    private fun packet(endpoint:Int, trailer:Int, offset:Int?=null):ByteArray {
        // Reserve bit 7 like CLI-Tool. Skip it when counting so sequence IDs
        // cannot alias during a long descriptor read.
        val n=++sequence
        val seq=(n and 127) or 0x80 or ((n shr 7) shl 8)
        val size=if(offset==null)0 else 30
        val request=ByteBuffer.allocate(if(offset==null)8 else 12).order(ByteOrder.LITTLE_ENDIAN)
            .putShort(seq.toShort()).putShort((endpoint or 0x8000).toShort()).putShort(size.toShort())
        if(offset!=null)request.putInt(offset)
        request.putShort(trailer.toShort())
        val reply=exchange(request.array())
        check(reply.size in 2..(size+2))
        val ack=ByteBuffer.wrap(reply).order(ByteOrder.LITTLE_ENDIAN).short
        check(ack==(seq or 0x8000).toShort())
        return reply.copyOfRange(2,reply.size)
    }

    private fun descriptor():ByteArray {
        val bytes=ByteArrayOutputStream()
        repeat(4096){
            val chunk=packet(0,1,bytes.size())
            if(chunk.isEmpty())return bytes.toByteArray()
            check(bytes.size()+chunk.size<=65536)
            bytes.write(chunk)
        }
        error("Fibre descriptor too long")
    }

    private fun endpoint(raw:ByteArray):Int {
        val json=JSONTokener(raw.decodeToString(throwOnInvalidSequence=true))
        val root=json.nextValue() as JSONArray
        require(json.nextClean()=='\u0000')
        val ids=mutableSetOf<Int>()
        fun validate(nodes:JSONArray,depth:Int){
            require(depth<=12)
            for(i in 0 until nodes.length()){
                val node=nodes.getJSONObject(i)
                if(node.has("id"))require(ids.add(node.get("id") as Int))
                for(key in listOf("members","inputs","outputs"))
                    if(node.has(key))validate(node.getJSONArray(key),depth+1)
            }
        }
        validate(root,0)
        fun JSONArray.member(name:String,type:String):JSONObject {
            val node=(0 until length()).map{getJSONObject(it)}.single{it.get("name")==name}
            require(node.get("type")==type)
            return node
        }
        require(root.member("","json").get("id")==0)
        val robot=root.member("robot","object").getJSONArray("members")
        val joints=robot.member("joint_all","object").getJSONArray("members")
        val function=joints.member("apply_home_offset","function")
        require(function.getJSONArray("inputs").length()==0 && function.getJSONArray("outputs").length()==0)
        val id=function.get("id") as Int
        require(id in 1..0x7fff)
        return id
    }

    private fun crc(raw:ByteArray):Int {
        var remainder=1 // REF fibre_publish uses PROTOCOL_VERSION for the JSON CRC.
        for(b in raw){
            remainder=remainder xor ((b.toInt() and 255) shl 8)
            repeat(8){
                val bit=if(remainder and 0x8000!=0)0x3d65 else 0
                remainder=((remainder shl 1) xor bit) and 0xffff
            }
        }
        return remainder
    }

    fun applyHomeOffset(){
        check(!attempted)
        attempted=true
        val raw=try{descriptor()}
        catch(e:CancellationException){throw e}
        catch(_:Exception){throw Notice("USB Fibre 接口读取失败，未发送零位指令")}
        val id=try{endpoint(raw)}
        catch(_:Exception){throw Notice("主控接口不匹配或不支持六轴零位，未发送")}
        // No retry: loss of the acknowledgement cannot distinguish failure
        // from a completed CAN broadcast.
        try{packet(id,crc(raw))}
        catch(e:CancellationException){throw e}
        catch(_:Exception){throw Notice("零位写入结果未确认，请核实，勿重复发送")}
    }
}
