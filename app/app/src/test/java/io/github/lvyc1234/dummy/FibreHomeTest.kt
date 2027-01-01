package io.github.lvyc1234.dummy

import kotlinx.coroutines.CancellationException
import org.junit.Assert.*
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder

class FibreHomeTest {
    private val tree="""[{"name":"","id":0,"type":"json","access":"r"},{"name":"robot","type":"object","members":[{"name":"joint_1","type":"object","members":[{"name":"apply_home_offset","id":9,"type":"function","inputs":[],"outputs":[]}]},{"name":"joint_all","type":"object","members":[{"name":"apply_home_offset","id":801,"type":"function","inputs":[],"outputs":[]}]}]}]"""
    private class Fake(descriptor:String,val chunk:Int=30){
        private val data=descriptor.toByteArray()
        private val used=mutableSetOf<Int>()
        var offset=0
        var eof=false
        var writes=0
        var trigger=0
        var crc=0
        fun reply(request:ByteArray):ByteArray {
            val buf=ByteBuffer.wrap(request).order(ByteOrder.LITTLE_ENDIAN)
            val seq=buf.short.toInt()
            assertTrue(seq>=0 && seq and 0x80!=0 && used.add(seq))
            val id=buf.short.toInt()
            assertTrue(id<0)
            val size=buf.short.toInt()
            val ack=byteArrayOf(request[0],(request[1].toInt() or 0x80).toByte())
            if((id and 0x7fff)==0){
                assertFalse(eof)
                assertEquals(12,request.size)
                assertEquals(30,size)
                assertEquals(offset,buf.int)
                assertEquals(1,buf.short.toInt())
                val part=data.copyOfRange(offset,minOf(data.size,offset+chunk))
                offset+=part.size
                eof=part.isEmpty()
                return ack+part
            }
            writes++
            assertTrue(eof)
            assertEquals(8,request.size)
            assertEquals(0,size)
            trigger=id and 0x7fff
            crc=buf.short.toInt() and 0xffff
            return ack
        }
    }

    @Test fun resolvesBroadcastByNameAndChecksumsOriginalBytes(){
        // Independent CLI-Tool protocol.py reference vectors, including high byte.
        for((id,crc) in listOf(801 to 0x81b8,23 to 0xc2f0)){
            val fake=Fake(tree.replace("801","$id"),if(id==801)30 else 1)
            val op=FibreHome(fake::reply)
            op.applyHomeOffset()
            assertEquals(id,fake.trigger)
            assertEquals(crc,fake.crc)
            assertTrue(runCatching{op.applyHomeOffset()}.isFailure)
            assertEquals(1,fake.writes)
        }
    }
    @Test fun incompatibleOrAmbiguousTreesCannotTrigger(){
        for(data in listOf(
            tree.replace("joint_all","joint_2"),tree.replace("robot","robot2"),
            tree.replace("801","32768"),tree.replace("801","0"),tree.replace("801","9"),
            tree.replace("801","\"15\""),tree.replace("function","float"),
            tree.replace("\"inputs\":[]","\"inputs\":[{}]"),
            tree.replace("\"outputs\":[]","\"outputs\":[{}]"),
            tree.replace("joint_1","joint_all"),tree.dropLast(10),tree+"junk","[]"
        )){
            val fake=Fake(data)
            val error=runCatching{FibreHome(fake::reply).applyHomeOffset()}.exceptionOrNull()
            assertTrue(error is Notice && error.reason.contains("不匹配"))
            assertEquals(0,fake.writes)
        }
    }
    @Test fun invalidDescriptorPacketOrCancellationDoesNotInvoke(){
        val fake=Fake(tree)
        val error=runCatching{FibreHome{fake.reply(it).also{r->r[0]=0}}.applyHomeOffset()}.exceptionOrNull()
        assertTrue(error is Notice && error.reason.contains("读取失败"))
        assertEquals(0,fake.writes)
        val cancel=runCatching{FibreHome{throw CancellationException()}.applyHomeOffset()}.exceptionOrNull()
        assertTrue(cancel is CancellationException)
    }
    @Test fun uncertainTriggerNeverRetries(){
        for(fault in 0..3){
            val fake=Fake(tree)
            val error=runCatching{
                FibreHome{
                    val reply=fake.reply(it)
                    if(fake.writes==0)reply else when(fault){
                        0->error("dropped")
                        1->byteArrayOf()
                        2->reply+byteArrayOf(1)
                        else->reply.also{r->r[1]=0}
                    }
                }.applyHomeOffset()
            }.exceptionOrNull()
            assertTrue(error is Notice && error.reason.contains("未确认"))
            assertEquals(1,fake.writes)
        }
    }
}
