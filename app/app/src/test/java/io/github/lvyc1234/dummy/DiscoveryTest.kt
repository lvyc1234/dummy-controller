package io.github.lvyc1234.dummy

import java.net.InetAddress
import java.net.Inet6Address
import org.junit.Assert.*
import org.junit.Test

class DiscoveryTest {
    private val v4=InetAddress.getByName("192.168.31.23")
    private val v6=InetAddress.getByName("fd00:1234::23")
    private val link=InetAddress.getByName("fe80::23")
    private fun txt(vararg fields:Pair<String,String>)=mapOf(
        "path" to "/ws","v" to "3","id" to "001122334455",
        "host" to "dummy-334455.local","alias" to "arm.local",*fields
    ).mapValues{it.value.toByteArray()}
    private fun device(vararg ips:InetAddress)=checkNotNull(
        discoveryRecord(ARM_SERVICE,"dummy",443,txt(),ips.toList()){7}
    )
    @Test fun bothFamiliesAndLocalAliases(){
        val result=device(link,v6,v4,v4)
        assertEquals(listOf("dummy-334455.local","arm.local"),result.names)
        assertEquals(listOf("192.168.31.23",canonicalHost(v6.hostAddress!!)!!),result.literals)
        assertEquals(listOf(v4,v6,link),result.routes)
        assertEquals(7,(result.routes.last() as Inet6Address).scopeId)
        val alreadyScoped=Inet6Address.getByAddress(null,link.address,11)
        assertEquals(11,(device(alreadyScoped).routes.single() as Inet6Address).scopeId)
        assertTrue(device(link).literals.isEmpty())
        val linkOnly=device(link)
        assertEquals(listOf("dummy-334455.local","arm.local"),linkOnly.names)
        assertTrue(linkOnly.literals.isEmpty())
        assertEquals(7,(linkOnly.routes.single() as Inet6Address).scopeId)
    }
    @Test fun android9SingleAddressAndLegacyHttps(){
        val old=discoveryRecord(HTTPS_SERVICE,"My DUMMY robot",443,emptyMap(),listOf(v4))!!
        assertEquals(listOf("192.168.31.23"),old.literals)
        assertTrue(old.names.isEmpty())
        assertNull(discoveryRecord(HTTPS_SERVICE,"Printer",443,emptyMap(),listOf(v4)))
        assertEquals(listOf(canonicalHost(v6.hostAddress!!)!!),device(v6).literals)
        val minimal=txt()-"host"-"alias"
        assertEquals(listOf("dummy-334455.local"),
            discoveryRecord(ARM_SERVICE,"arm",443,minimal,listOf(v4))!!.names)
        assertEquals(listOf("arm.local","dummy-334455.local"),
            discoveryRecord(ARM_SERVICE,"arm",443,txt("host" to "arm.local"),listOf(v4))!!.names)
    }
    @Test fun unrelatedTxtAndUnusableAddresses(){
        for(change in listOf("id" to "001122","v" to "2","path" to "/other","host" to "dummy-aabbcc.example"))
            assertNull(discoveryRecord(ARM_SERVICE,"arm",443,txt(change),listOf(v4)))
        for(bad in listOf("x.local.net","x.y.local","-foo.local","x:443.local","arm.local/","https://arm.local")){
            val r=discoveryRecord(ARM_SERVICE,"arm",443,txt("alias" to bad),listOf(v4))!!
            assertEquals(listOf("dummy-334455.local"),r.names)
        }
        assertNull(discoveryRecord(ARM_SERVICE,"arm",80,txt(),listOf(v4)))
        val unusable=listOf("127.0.0.1","::","0.0.0.0","ff02::fb","224.0.0.251","::1").map(InetAddress::getByName)
        assertNull(discoveryRecord(ARM_SERVICE,"arm",443,txt(),unusable))
    }
    @Test fun routeExpiryChangesAndAmbiguousAliases(){
        var now=5L
        val cache=LocalRouteCache{now}
        cache.publish(device(v4,v6))
        assertEquals(listOf(v4,v6),cache.addresses("ARM.LOCAL."))
        assertTrue(cache.addresses("arm.example").isEmpty())
        now+=20
        cache.publish(device(v6))
        assertEquals(listOf(v6),cache.addresses("arm.local"))
        val second=discoveryRecord(ARM_SERVICE,"other",443,
            txt("id" to "001122abcdef","host" to "dummy-abcdef.local"),listOf(v4))!!
        assertFalse("arm.local" in cache.publish(second))
        assertTrue(cache.addresses("arm.local").isEmpty())
        assertEquals(listOf(v6),cache.addresses("dummy-334455.local"))
        assertEquals(listOf(v4),cache.addresses("dummy-abcdef.local"))
        now+=60_000
        assertTrue(cache.addresses("dummy-abcdef.local").isEmpty())
        cache.publish(device(v4))
        cache.clear()
        assertTrue(cache.addresses("arm.local").isEmpty())
    }
    @Test fun multipleAddressesAndLegacyServiceRepresentOneDevice(){
        val scan=DiscoveryResults(emptySet(),emptySet())
        scan.advertise(discoveryRecord(HTTPS_SERVICE,"Dummy",443,emptyMap(),listOf(v4,v6))!!)
        assertEquals(setOf("192.168.31.23"),scan.visible())
        val custom=discoveryRecord(ARM_SERVICE,"Dummy",443,
            txt("host" to "dummy-aabbcc.local"),listOf(v4,v6,link)){7}!!
        scan.advertise(custom)
        scan.advertise(custom)
        assertEquals(setOf("dummy-aabbcc.local"),scan.visible())
        assertNull(scan.confirmedPin("dummy-aabbcc.local"))
    }
    @Test fun ambiguousMdnsNamesUseUniqueAlternatives(){
        val scan=DiscoveryResults(emptySet(),emptySet())
        scan.advertise(discoveryRecord(ARM_SERVICE,"One",443,txt("host" to "arm.local"),listOf(v4))!!)
        assertEquals(setOf("arm.local"),scan.visible())
        scan.advertise(discoveryRecord(ARM_SERVICE,"Two",443,
            txt("id" to "001122abcdef","host" to "arm.local"),listOf(v6))!!)
        assertEquals(setOf("dummy-334455.local","dummy-abcdef.local"),scan.visible())
        assertEquals(setOf("192.168.31.23","fd00:1234::23"),scan.visible{false})
    }
    @Test fun successfulProbesPreferSavedAddressWithoutTransferringTrust(){
        val scan=DiscoveryResults(setOf("robot.example"),setOf("192.168.31.23"))
        scan.advertise(device(v4,v6))
        scan.confirm("192.168.31.23","A",v4)
        assertEquals(setOf("192.168.31.23"),scan.visible())
        scan.confirm("robot.example","A",v6)
        assertEquals(setOf("robot.example"),scan.visible())
        assertEquals("A",scan.confirmedPin("192.168.31.23"))
        assertNull(scan.confirmedPin("arm.local"))
        assertNull(scan.confirmedPin("fd00:1234::23"))
        val dnsOnly=DiscoveryResults(setOf("robot.example"),emptySet())
        dnsOnly.confirm("robot.example","A",v6)
        dnsOnly.advertise(device(v4,v6))
        assertEquals(setOf("robot.example"),dnsOnly.visible())
    }
    @Test fun savedOrPairedHostRequiresAnActualProbe(){
        val scan=DiscoveryResults(setOf("dummy-334455.local"),setOf("192.168.31.23"))
        scan.advertise(device(v4))
        assertNull(scan.confirmedPin("192.168.31.23"))
        assertEquals(setOf("arm.local"),scan.visible())
        scan.confirm("dummy-334455.local","A",v4)
        assertEquals(setOf("dummy-334455.local"),scan.visible())
        assertNull(scan.confirmedPin("192.168.31.23"))
    }
}
