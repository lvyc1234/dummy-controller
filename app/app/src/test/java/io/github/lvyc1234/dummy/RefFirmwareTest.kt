package io.github.lvyc1234.dummy

import java.io.IOException
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.KeyPairGenerator
import java.security.MessageDigest
import java.security.Signature
import java.security.spec.ECGenParameterSpec
import java.io.File
import kotlinx.coroutines.runBlocking
import org.junit.Assert.*
import org.junit.Test

/** Offline fixtures signed by ephemeral JVM test keys, never by a bundled secret. */
class RefFirmwareTest {
    private val pair=KeyPairGenerator.getInstance("EC").apply{initialize(ECGenParameterSpec("secp256r1"))}.generateKeyPair()
    private val xy=refHex(pair.public.encoded.takeLast(64).toByteArray())
    private val before=RefInfo.fromUsb("REF1 A 1.0.0 0.9.1 idle 0")
    private fun slot(base:Int,n:Int,version:String="1.0.1",reset:Int=base+0x189,sp:Int=0x20020000):ByteArray {
        val body=ByteBuffer.allocate(n).order(ByteOrder.LITTLE_ENDIAN).putInt(sp).putInt(reset).array()
        val header=ByteBuffer.allocate(160).order(ByteOrder.LITTLE_ENDIAN)
        header.put("DMYREF01DUMMY-F405RG".toByteArray())
        header.position(24);header.put(version.toByteArray())
        header.position(40);header.putInt(base).putInt(n).putInt(refVersion(version)).putInt(0)
        header.put(MessageDigest.getInstance("SHA-256").digest(body))
        val der=Signature.getInstance("SHA256withECDSA").run{
            initSign(pair.private);update(header.array(),0,96);sign()
        }
        var pos=2
        for(i in 0..1){
            check(der[pos++]==2.toByte())
            val size=der[pos++].toInt()
            val scalar=der.copyOfRange(pos,pos+size).takeLast(32).toByteArray()
            header.position(96+i*32+32-scalar.size)
            header.put(scalar)
            pos+=size
        }
        return header.array()+body
    }
    private val a=slot(0x08020000,4096)
    private val b=slot(0x08080000,4123)
    private val pack=RefFirmware.parse(a+b,xy)
    @Test fun uidThroughReenumeration(){
        assertEquals("123456789ABC",refUid("123456789abc","123456789ABC"))
        assertEquals("123456789ABC",refUid(null,"123456789ABC"))
        assertNull(refUid("123456789ABC","123456789ABD"))
        assertNull(refUid("123456789AB",null))
        assertNull(refUid(null,null))
        assertNull(refUid("123456789ABZ",null))
    }
    @Test fun versionsAndStates() {
        assertEquals(999999999,refVersion("999.999.999"))
        for(v in listOf("-1.0.0","1.0.01","1.2.1000","1.0","1.x.1","0.0.0\n"))
            assertTrue(runCatching{refVersion(v)}.isFailure)
        val json="""{"model":"DUMMY-F405RG","slot":"A","version":"1.0.0","previous":"0.9.1","valid":true,"state":"idle","capacity":392704,"written":0,"reason":0}"""
        assertEquals(before,RefInfo.fromWifi(json))
        for(bad in listOf(json.replace("F405RG","F405RE"),json.replace("392704","392705"),
            json.replace("true","false"),json.replace("idle","xyz")))
            assertTrue(runCatching{RefInfo.fromWifi(bad)}.isFailure)
        for(bad in listOf("REF1 C 1.0.0 - idle 0","REF1 A 1.0.0 - idle 9","REF1 A 0.0.0 - recovery 0",
            "REF1 B 1.0.0 - idle 0 2","REF1 ERR BUSY","REF1 A 1.0.0 - idle 01"))
            assertTrue(runCatching{RefInfo.fromUsb(bad)}.isFailure)
        val recovery=RefInfo.fromUsb("REF1 B 0.0.0 - recovery 0")
        assertTrue(recovery.canInstall);assertFalse(recovery.canRollback)
        assertArrayEquals(a.copyOf(160),pack.forDevice(recovery).header)
        assertArrayEquals(b.copyOfRange(160,b.size),pack.forDevice(before).payload)
        assertTrue(runCatching{pack.forDevice(before.copy(version="1.0.1"))}.isFailure)
        assertTrue(runCatching{pack.forDevice(before.copy(version="1.1.0"))}.isFailure)
    }
    @Test fun packageIntegrity(){
        assertEquals("1.0.1",pack.version)
        assertTrue(runCatching{RefFirmware.read((a+b).inputStream())}.isFailure)
        for(data in listOf(a,b,a+a,b+a,a+b+0.toByte(),a+b.copyOf(160),a+slot(0x08080000,4096,"1.0.2"),
            a+slot(0x08080000,4095),slot(0x08020000,4096,reset=0x08020188)+b,
            slot(0x08020000,4096,reset=0x08020187)+b,slot(0x08020000,4096,reset=0x08021001)+b,
            slot(0x08020000,4096,sp=0x20000000)+b,slot(0x08020000,4096,sp=0x20000004)+b))
            assertTrue(runCatching{RefFirmware.parse(data,xy)}.isFailure)
        for(base in listOf(0,a.size))for(p in listOf(0,8,23,24,40,44,48,52,56,88,96,128,159,160,190,4255)){
            val data=a+b
            data[base+p]=(data[base+p].toInt() xor 1).toByte()
            assertTrue(runCatching{RefFirmware.parse(data,xy)}.isFailure)
        }
        assertTrue(runCatching{RefFirmware.read(ByteArray(785729).inputStream())}.isFailure)
        val prefix="3059301306072a8648ce3d020106082a8648ce3d03010703420004"
        val key=(prefix+REF_SIGNING_KEY).chunked(2).map{it.toInt(16).toByte()}.toByteArray()
        assertEquals("7b01fb5e30849107dae76b5161f58c77c287a1fc87a429c72b3f2f43b8a82d40",
            refHex(MessageDigest.getInstance("SHA-256").digest(key)))
        System.getenv("DUMMY_REF_SIGNED_IMAGE")?.let{path->
            File(path).inputStream().use{assertTrue(refVersion(RefFirmware.read(it).version)>0)}
        }
    }

    private inner class Emulated:RefSerial(){
        val commands=mutableListOf<String>()
        var status="REF1 A 1.0.0 0.9.1 idle 0"
        var badAck=false
        var unconfirmed=false
        var rolled=false
        var changed=false
        var bytes=byteArrayOf()
        override suspend fun detach(){}
        override suspend fun afterCommit(){}
        override suspend fun exchange(line:String,timeoutMs:Long):String {
            commands+=line
            return when{
                line=="?REF"->status
                line=="!REF UPDATE ISOLATED"->{
                    status=if(changed)"REF1 B 1.0.0 0.9.1 boot 0" else "REF1 A 1.0.0 0.9.1 boot 0"
                    "REF1 READY"
                }
                line.startsWith("REF1 START ")->{
                    assertEquals("REF1 START "+refHex(b.copyOf(160)),line)
                    assertEquals(15000L,timeoutMs)
                    "REF1 READY"
                }
                line.startsWith("REF1 DATA ")->{
                    val fields=line.split(' ')
                    assertEquals(bytes.size,fields[2].toInt())
                    assertTrue(fields[3].length in 2..1024)
                    bytes+=fields[3].chunked(2).map{it.toInt(16).toByte()}.toByteArray()
                    if(badAck)"REF1 OK 0" else "REF1 OK "+bytes.size
                }
                line=="REF1 FINISH"->{
                    status=if(rolled)"REF1 A 1.0.0 - idle 1" else "REF1 B 1.0.1 1.0.0 idle 0"
                    if(unconfirmed)throw IOException("Lost final ACK")
                    "REF1 REBOOT"
                }
                line=="REF1 ROLLBACK"->{status="REF1 B 0.9.1 1.0.0 idle 2";"REF1 REBOOT"}
                line=="REF1 ABORT"->"REF1 ABORTED"
                else->error("Unexpected action")
            }
        }
    }
    @Test fun updateAndRollback()=runBlocking {
        val usb=Emulated().apply{unconfirmed=true}
        val pct=mutableListOf<Int>()
        val result=updateRef(usb,before,pack){_,progress,_->pct.add(progress)}
        assertEquals("1.0.1",result.version)
        assertEquals(pct.sorted(),pct);assertEquals(100,pct.last())
        assertArrayEquals(b.copyOfRange(160,b.size),usb.bytes)
        assertEquals(1,usb.commands.count{it=="REF1 FINISH"})
        assertFalse(usb.commands.contains("REF1 ABORT"))
        val rollback=Emulated()
        val old=updateRef(rollback,before,null){_,_,_->}
        assertEquals(2,old.reason);assertEquals(before.previous,old.version)
        assertFalse(old.confirms(before,before.previous,false))
        assertFalse(rollback.commands.any{it.startsWith("REF1 START")})
    }
    @Test fun onlyRetryReadOperations()=runBlocking {
        val bad=Emulated().apply{badAck=true}
        assertTrue(runCatching{updateRef(bad,before,pack){_,_,_->}}.isFailure)
        assertEquals("REF1 ABORT",bad.commands.last())
        assertEquals(1,bad.commands.count{it.startsWith("REF1 DATA")})
        val rolled=Emulated().apply{rolled=true}
        val error=runCatching{updateRef(rolled,before,pack){_,_,_->}}.exceptionOrNull()
        assertTrue((error as? Notice)?.reason?.contains("自动回退")==true)
        val changed=Emulated().apply{changed=true}
        assertTrue(runCatching{updateRef(changed,before,pack){_,_,_->}}.isFailure)
        assertFalse(changed.commands.any{it.startsWith("REF1 START")})
        val stale=Emulated()
        assertTrue(runCatching{updateRef(stale,before.copy(version="0.9.0"),pack){_,_,_->}}.isFailure)
        assertEquals(listOf("?REF"),stale.commands)
    }
}
