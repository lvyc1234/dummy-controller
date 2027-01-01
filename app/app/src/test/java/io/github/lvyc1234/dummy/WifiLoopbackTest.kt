package io.github.lvyc1234.dummy

import okhttp3.Dns
import org.junit.Assert.*
import org.junit.Test
import java.io.DataInputStream
import java.net.*
import java.nio.file.Files
import java.nio.file.Paths
import java.security.KeyStore
import java.security.MessageDigest
import java.util.Base64
import java.util.concurrent.CountDownLatch
import java.util.concurrent.FutureTask
import java.util.concurrent.TimeUnit.SECONDS
import javax.net.SocketFactory
import javax.net.ssl.*
import kotlin.concurrent.thread

/** Exercise the actual OkHttp client with a temporary device key, without LAN access. */
class WifiLoopbackTest {
    private class Device {
        val tls = SSLContext.getInstance("TLS")
        val spki: String
        val der: String

        init {
            val dir = Files.createTempDirectory("dummy-tls")
            val path = dir.resolve("test.p12")
            val password = "loopback-only"
            val store = KeyStore.getInstance("PKCS12")
            try {
                val exe = if (System.getProperty("os.name").orEmpty().startsWith("Windows")) "keytool.exe" else "keytool"
                val tool = Paths.get(System.getProperty("java.home"), "bin", exe)
                val proc = ProcessBuilder(tool.toString(), "-genkeypair", "-alias", "arm",
                    "-keystore", path.toString(), "-storetype", "PKCS12", "-storepass", password,
                    "-keyalg", "EC", "-groupname", "secp256r1", "-dname", "CN=dummy.local",
                    "-ext", "SAN=IP:192.0.2.7,IP:2001:db8::7,DNS:arm.local,DNS:arm.example",
                    "-ext", "EKU=serverAuth", "-validity", "2", "-noprompt")
                    .redirectErrorStream(true).start()
                if (!proc.waitFor(30, SECONDS)) {
                    proc.destroyForcibly().waitFor()
                    error("keytool timeout")
                }
                check(proc.exitValue() == 0) { proc.inputStream.bufferedReader().readText() }
                Files.newInputStream(path).use { store.load(it, password.toCharArray()) }
            } finally {
                Files.deleteIfExists(path)
                Files.deleteIfExists(dir)
            }
            val manager = KeyManagerFactory.getInstance(KeyManagerFactory.getDefaultAlgorithm())
            manager.init(store, password.toCharArray())
            tls.init(manager.keyManagers, null, null)
            fun fingerprint(bytes: ByteArray) = MessageDigest.getInstance("SHA-256").digest(bytes)
                .joinToString("") { "%02x".format(it) }
            val cert = store.getCertificate("arm")
            der = fingerprint(cert.encoded)
            spki = fingerprint(cert.publicKey.encoded)
            assertEquals("192.0.2.7" to spki, pairing(cert.encoded.inputStream()))
        }
    }

    private companion object {
        val device by lazy { Device() }
        val cookie = "__Host-arm=" + "7f".repeat(32)
        val v4 = InetAddress.getByAddress(byteArrayOf(127, 0, 0, 1))
        val v6 = InetAddress.getByAddress(ByteArray(16).also { it[15] = 1 })
    }

    // OkHttp bypasses Dns.lookup for IP literals. Redirect at connect time so
    // even literal hosts can only reach the ephemeral test listener.
    private class Loopback(private val target: InetSocketAddress, private val fallback:Boolean) : SocketFactory(), Dns {
        init { require(target.address.isLoopbackAddress) }
        @Volatile var failedFirst=false
        override fun lookup(hostname: String) = if(fallback)listOf(v6,v4) else listOf(target.address)
        override fun createSocket() = object : Socket() {
            override fun connect(endpoint: SocketAddress, timeout: Int) {
                if(fallback&&(endpoint as InetSocketAddress).address==v6){
                    failedFirst=true
                    throw ConnectException("IPv6 unreachable in simulated LAN")
                }
                super.connect(target, timeout)
            }
        }
        override fun createSocket(h: String, p: Int): Socket = error("unexpected connection")
        override fun createSocket(h: InetAddress, p: Int): Socket = error("unexpected connection")
        override fun createSocket(h: String, p: Int, l: InetAddress, n: Int): Socket = error("unexpected connection")
        override fun createSocket(h: InetAddress, p: Int, l: InetAddress, n: Int): Socket = error("unexpected connection")
    }

    private fun exercise(address: String, authority: String, pin: String = device.spki,
                         legacy: Boolean = false, reject: Boolean = false, fallback:Boolean=false) {
        val factory = device.tls.serverSocketFactory
        val listener = if (':' in address) {
            try { factory.createServerSocket(0, 4, v6) }
            catch (_: SocketException) { factory.createServerSocket(0, 4, v4) }
        } else factory.createServerSocket(0, 4, v4)
        listener.use { server ->
            if (':' in address) println("IPv6 authority tested over loopback ${server.inetAddress.hostAddress}")
            server.soTimeout = 7000
            val port = server.localPort
            val loop = Loopback(InetSocketAddress(server.inetAddress, port),fallback)
            val wifi = Wifi("$authority:$port", pin, loop, sockets=loop)
            assertEquals(endpoint(address)?.host,endpoint(wifi.ip)?.host)
            assertEquals(port,wifi.securePort)
            val task = FutureTask<Unit> {
                if (reject) {
                    server.accept().use {
                        it.soTimeout = 5000
                        // A rejected peer must receive no application data.
                        val first = try { it.getInputStream().read() }
                            catch (_: SSLException) { -1 } catch (_: SocketException) { -1 }
                        assertEquals(-1, first)
                    }
                } else {
                    val service=if(legacy)emptyList() else listOf("POST /api/ota/chunk","POST /api/resume","GET /api/system","POST /ports")+
                        listOf("GET /api/ref","POST /api/ref/start","POST /api/ref/chunk",
                            "POST /api/ref/finish","POST /api/ref/rollback","POST /api/ref/abort")
                    for (request in listOf("POST /login", "GET /api/network")) {
                        server.accept().use { serve(it, request, "$authority:$port", legacy) }
                    }
                    val conn=server.accept()
                    val channel=FutureTask<Unit>{conn.use{serve(it,"GET /ws","$authority:$port",legacy)}}
                    thread(isDaemon=true){channel.run()}
                    for(request in service)server.accept().use{serve(it,request,"$authority:$port",legacy)}
                    channel.get(8,SECONDS)
                }
            }
            thread(isDaemon = true, name = "loopback-device") { task.run() }
            val opened = CountDownLatch(1)
            val pong = CountDownLatch(1)
            try {
                val login = runCatching {
                    wifi.login("operator", "fixture", { opened.countDown() },
                        { if (it == "@pong") pong.countDown() }, {})
                }
                if (reject) {
                    assertTrue("TLS should reject $address: ${login.exceptionOrNull()}",
                        login.exceptionOrNull() is SSLException)
                } else {
                    login.getOrThrow()
                    assertTrue("WSS did not open", opened.await(6, SECONDS))
                    assertEquals(device.spki, wifi.verifiedSpki)
                    if (legacy) assertNull(wifi.network)
                    else assertEquals("arm.local", wifi.network?.mdns)
                    assertTrue(wifi.write("?ping"))
                    assertTrue("No WSS reply", pong.await(6, SECONDS))
                    if(!legacy){
                        wifi.service("ota/chunk",ByteArray(4096){it.toByte()},4096)
                        wifi.service("resume")
                        assertEquals("4.0.0",wifi.systemInfo().version)
                        assertFalse(wifi.savePorts(ExtraPorts(8080,8443,false,true)))
                        assertEquals("1.0.0",wifi.refInfo().version)
                        wifi.service("ref/start",ByteArray(160){it.toByte()})
                        wifi.service("ref/chunk",ByteArray(4096){it.toByte()},0)
                        wifi.service("ref/finish")
                        wifi.service("ref/rollback")
                        wifi.service("ref/abort")
                    }
                    if(fallback)assertTrue(loop.failedFirst)
                }
            } finally {
                wifi.close()
                task.get(9, SECONDS)
            }
        }
    }

    private fun serve(socket: Socket, request: String, authority: String, legacy: Boolean) {
        socket.soTimeout = 5000
        val input = DataInputStream(socket.getInputStream())
        val out = socket.getOutputStream()
        fun line() = buildString {
            while (length < 2048) {
                val c = input.readUnsignedByte().toChar()
                if (c == '\n') break
                if (c != '\r') append(c)
            }
        }
        assertEquals("$request HTTP/1.1", line())
        val headers = generateSequence { line().takeIf { it.isNotEmpty() } }.take(40)
            .associate { it.substringBefore(':').lowercase() to it.substringAfter(':').trim() }
        assertEquals(authority, headers["host"])
        assertEquals("https://$authority", headers["origin"])
        fun send(text: String) { out.write(text.toByteArray()); out.flush() }
        if (request == "POST /login") {
            assertNull(headers["cookie"])
            val body = ByteArray(headers.getValue("content-length").toInt())
            input.readFully(body)
            assertEquals("operator\nfixture", String(body))
            send("HTTP/1.1 200 OK\r\nSet-Cookie: $cookie; Path=/; Secure; HttpOnly; SameSite=Strict\r\n" +
                "Connection: close\r\nContent-Length: 2\r\n\r\nok")
            return
        }
        assertEquals(cookie, headers["cookie"])
        if(request=="GET /api/ref"){
            val json="""{"model":"DUMMY-F405RG","slot":"B","version":"1.0.0","previous":"","valid":true,"state":"idle","capacity":392704,"written":0,"reason":0}"""
            send("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: ${json.length}\r\n\r\n$json")
            return
        }
        if(request.startsWith("POST /api/ref/")){
            assertEquals("isolated",headers["x-arm-safe"])
            val body=ByteArray(headers.getValue("content-length").toInt())
            input.readFully(body)
            val action=request.substringAfterLast("/")
            val bytes=when(action){"start"->160; "chunk"->4096;else->0}
            assertArrayEquals(ByteArray(bytes){it.toByte()},body)
            if(action=="chunk")assertEquals("0",headers["x-offset"]) else assertNull(headers["x-offset"])
            val reply=when(action){"start"->"ready";"chunk"->"ok";"abort"->"aborted";else->"restarting"}
            send("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: ${reply.length}\r\n\r\n$reply")
            return
        }
        if(request=="POST /api/ota/chunk"||request=="POST /api/resume"){
            assertEquals("isolated",headers["x-arm-safe"])
            val body=ByteArray(headers.getValue("content-length").toInt())
            input.readFully(body)
            if(request.endsWith("chunk")){
                assertEquals("4096",headers["x-offset"])
                assertArrayEquals(ByteArray(4096){it.toByte()},body)
            }else assertEquals(0,body.size)
            send("HTTP/1.1 200 OK\r\nSet-Cookie: $cookie; Path=/; Secure; HttpOnly; SameSite=Strict\r\nConnection: close\r\nContent-Length: 2\r\n\r\nok")
            return
        }
        if(request=="POST /ports"){
            assertEquals("isolated",headers["x-arm-safe"])
            val body=ByteArray(headers.getValue("content-length").toInt())
            input.readFully(body)
            assertEquals("0\n1\n8080\n8443",String(body))
            send("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 9\r\n\r\nunchanged")
            return
        }
        if(request=="GET /api/system"){
            val body="""{"model":"DUMMY-V2-PICO-D4","version":"4.0.0","slot":"ota_0","previous":"","boot":123,"valid":true,"state":"idle","trial":0,"flash":4194304,"capacity":1966080,"heap":250000,"free":89000,"minimum":45000}"""
            send("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: ${body.length}\r\n\r\n$body")
            return
        }
        if (request == "GET /api/network") {
            val status = if (legacy) "404 Not Found" else "200 OK"
            val json = if (legacy) "" else """{"ip4":"192.0.2.7","ip6":["2001:db8::7"],"mdns":"arm.local",
                "domain":"arm.example","discovery":true,"profile":{"ip4":"","ip6":""}}"""
            send("HTTP/1.1 $status\r\nConnection: close\r\nContent-Length: ${json.length}\r\n\r\n$json")
            return
        }
        assertEquals("websocket", headers["upgrade"]?.lowercase())
        val key = headers.getValue("sec-websocket-key") + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
        val accept = Base64.getEncoder().encodeToString(MessageDigest.getInstance("SHA-1").digest(key.toByteArray()))
        send("HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: websocket\r\n" +
            "Sec-WebSocket-Accept: $accept\r\n\r\n")
        assertEquals(0x81, input.readUnsignedByte())
        assertEquals(0x86, input.readUnsignedByte())
        val mask = ByteArray(4).also(input::readFully)
        val text = ByteArray(6) { (input.readUnsignedByte() xor mask[it % 4].toInt()).toByte() }
        assertEquals("?ping\n", String(text))
        out.write(byteArrayOf(0x81.toByte(), 5) + "@pong".toByteArray())
        out.flush()
        assertEquals(0x88, input.readUnsignedByte())
        assertEquals(0x82, input.readUnsignedByte())
        input.readFully(ByteArray(6)) // mask and the two-byte normal closure code
        out.write(byteArrayOf(0x88.toByte(), 2, 3, 0xe8.toByte()))
        out.flush()
    }

    @Test fun ipv6SanAndBracketedOrigin() = exercise("[2001:0DB8::7]", "[2001:db8::7]")
    @Test fun unreachableV6ThenWorkingV4() = exercise("arm.example", "arm.example", fallback=true)
    @Test fun ipv4LegacyDerPinAndNoMetadata() = exercise("192.0.2.7", "192.0.2.7", device.der, legacy = true)
    @Test fun localAliasAndDnsName() {
        exercise("ARM.local", "arm.local")
        exercise("arm.example", "arm.example")
    }
    @Test fun unrelatedKeyRefusedBeforeLogin() = exercise("arm.local", "arm.local", "0".repeat(64), reject = true)
    @Test fun wrongSanRefusedEvenWithCorrectKey() = exercise("other.example", "other.example", reject = true)
}
