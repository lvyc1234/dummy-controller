package io.github.lvyc1234.dummy

import org.junit.Assert.*
import org.junit.Test

class HostTest {
    @Test fun parsesLoggedInNetworkState(){
        val summary=networkSummary("""{"ip4":"192.168.31.23","ip6":["fd00::23","fe80::23"],
            "mdns":"arm.local","domain":"arm.local","discovery":true,
            "profile":{"ip4":"","ip6":"fd00::23"}}""")
        assertEquals("192.168.31.23",summary.ip4)
        assertEquals(listOf("fd00::23","fe80::23"),summary.ip6)
        assertFalse(summary.fixed4)
        assertTrue(summary.fixed6)
        assertTrue(summary.discovering)
        assertEquals("arm.local",summary.mdns)
    }
    @Test fun canonicalizesIpv4AndDnsNames(){
        assertEquals("192.168.31.23",canonicalHost("192.168.31.23"))
        assertEquals("8.8.8.8",canonicalHost("8.8.8.8"))
        assertEquals("arm.example.com",canonicalHost("ARM.Example.COM"))
        assertEquals("dummy-aabbcc.local",canonicalHost("dummy-aabbcc.local"))
        assertTrue(validIp("192.168.31.23"))
        assertFalse(validIp("example.com"))
    }

    @Test fun canonicalizesBracketedAndExpandedIpv6(){
        assertEquals("2001:db8::1",canonicalHost("[2001:0db8:0000:0000:0000:0000:0000:0001]"))
        assertEquals("2001:db8::1",canonicalHost("2001:db8::1"))
        assertEquals("1:0:0:2::3",canonicalHost("1:0:0:2:0:0:0:3"))
    }

    @Test fun rejectsAmbiguousOrUnroutableHosts(){
        for(host in listOf("","0.0.0.0","127.0.0.1","224.0.0.1","192.168.001.1",
            "999.1.1.1","::","::1","fe80::1","ff02::1","[2001:db8::1","example","a.b.local",
            "[arm.local]","[192.168.1.3]","[fd00::1]:443","foo.123","arm.local:443",
            "https://arm.local","a@arm.local","fd00:00000::1","fd00::1::2","fd00::1/64"))
            assertNull("$host should be rejected",canonicalHost(host))
        assertNull(canonicalHost("fe80::1%wlan0"))
        assertNull(canonicalHost("::ffff:192.168.1.2"))
    }

    @Test fun explicitSecurePortsAndLegacyKeys(){
        assertEquals("2001:db8::7",endpoint("[2001:db8::7]:443")?.key)
        assertEquals("2001:db8::7443",endpoint("2001:db8::7443")?.key)
        assertEquals("[2001:db8::7]:7443",endpoint("https://[2001:0DB8::7]:7443/")?.key)
        assertEquals("arm.local:8443",endpoint("ARM.LOCAL:8443")?.key)
        assertEquals("192.0.2.7:65535",endpoint("192.0.2.7:65535")?.authority)
        for(value in listOf("arm.local:80","arm.local:","[fd00::1]:0","arm.local:65536","foo.test:+4",
            "[fd00::1]:0443","arm.local:123/","http://arm.local","https://u@arm.local","arm.local:7 4",
            "https://2001:db8::1","https://arm.local/ws","arm.local:7443?x=1"))assertNull(value,endpoint(value))
    }
    @Test fun sameHostPinOnly(){
        val old=Device("fd00::1","a","operator")
        assertEquals(old,listOf(old).knownDevice("[fd00::1]:7443"))
        assertNull(listOf(old).knownDevice("[fd00::2]:7443"))
        assertNull(listOf(old,old.copy(ip="[fd00::1]:1234",pin="b")).knownDevice("[fd00::1]:8443"))
    }
    @Test fun portPreferencesAndDiagnostics(){
        val p=networkSummary("""{"ip4":"","ip6":[],"mdns":"arm.local","profile":{},
            "ports":{"http":7080,"https":8443,"httpReady":false,"httpsReady":true,"httpOn":false,"httpsOn":true}}""").ports!!
        assertEquals("0\n1\n7080\n8443",String(p.body()))
        for(other in listOf(p.copy(https=7080),p.copy(http=80),p.copy(http=443),p.copy(https=65536)))
            assertTrue(runCatching{other.body()}.isFailure)
        assertTrue(connectionError(java.net.SocketTimeoutException(),7443).contains("7443"))
        assertTrue(connectionError(java.net.ConnectException("ECONNREFUSED"),443).contains("拒绝"))
        assertTrue(connectionError(java.net.NoRouteToHostException(),443).contains("不可达"))
        assertTrue(connectionError(javax.net.ssl.SSLPeerUnverifiedException("test"),443).contains("证书"))
    }
}
