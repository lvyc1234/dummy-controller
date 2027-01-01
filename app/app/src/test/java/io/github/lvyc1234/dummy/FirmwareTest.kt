package io.github.lvyc1234.dummy

import org.junit.Test
import org.junit.Assert.*
import java.io.File

class FirmwareTest {
    private val before=BridgeInfo("4.0.0",123,"ota_0","",true,"idle",0,4194304,1966080,245760,81920,61440)
    @Test fun signedHeader(){
        val header="44554d4d5941423144554d4d592d56322d5049434f2d4434342e302e31000000000000000000000000000000000000000000000000000000406a0e0001000000a5146a01d853b34bc67c46f482c787a8b28f41320f07219b7136904a9247e570f14c420ef51bf94fdfc5c9e56e787bcca289348a168bdaa405a98c8f0bf2a635d5ea125d695b6ac7f23d2dfa1af2f1d551a2085a8a3f141ac40d51408f87f9bb".chunked(2).map{it.toInt(16).toByte()}.toByteArray()
        checkRelease(header)
        for(i in listOf(0,8,24,56,60,64,96,128,159)){
            val bad=header.clone()
            bad[i]=(bad[i].toInt() xor 1).toByte()
            assertTrue(runCatching{checkRelease(bad)}.isFailure)
        }
    }
    @Test fun versionAndResult(){
        assertTrue(versionCodeOf("4.10.0")>versionCodeOf("4.9.9999"))
        listOf("1.2","1.2.3a","01.1.1","4.0.10000").forEach{assertTrue(runCatching{versionCodeOf(it)}.isFailure)}
        val actual=before.copy(version="4.0.1",boot=456,slot="ota_1")
        assertTrue(actual.confirms(before,"4.0.1"))
        for(test in listOf(before,actual.copy(valid=false),actual.copy(slot="ota_0"),actual.copy(boot=123),actual.copy(state="checking")))
            assertFalse(test.confirms(before,"4.0.1"))
    }
    @Test fun boundedInputAndTrial(){
        for(size in listOf(0,160,65536,before.capacity+161))
            assertTrue(runCatching{Firmware.read(ByteArray(size).inputStream(),before)}.isFailure)
        assertEquals("网络 名称\npassword",String(wifiData("网络 名称","password")))
        for(name in listOf("","a\nb","网络".repeat(6)))assertTrue(runCatching{wifiData(name,"password")}.isFailure)
        for(p in listOf("short","password\n","1".repeat(64)))assertTrue(runCatching{wifiData("test",p)}.isFailure)
        System.getenv("DUMMY_SIGNED_IMAGE")?.let{
            val data=File(it).readBytes()
            assertEquals("4.0.1",Firmware.read(data.inputStream(),before).version)
            data[data.lastIndex]=0
            data[data.lastIndex-1]=(data[data.lastIndex-1].toInt() xor 1).toByte()
            assertTrue(runCatching{Firmware.read(data.inputStream(),before)}.isFailure)
        }
    }
}
