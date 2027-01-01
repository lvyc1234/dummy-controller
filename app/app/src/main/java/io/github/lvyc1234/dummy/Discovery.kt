package io.github.lvyc1234.dummy

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.net.wifi.WifiManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import java.net.Inet6Address
import java.net.InetAddress
import java.net.NetworkInterface
import java.util.ArrayDeque
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

@Suppress("DEPRECATION")
private fun scopeIndex(ctx:Context,reported:Network?=null):Int?=runCatching{
    val cm=ctx.getSystemService(ConnectivityManager::class.java)?:return null
    fun wifi(n:Network)=cm.getNetworkCapabilities(n)?.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)==true
    val network=reported?:cm.activeNetwork?.takeIf(::wifi)?:cm.allNetworks.singleOrNull(::wifi)?:return null
    val name=cm.getLinkProperties(network)?.interfaceName?:return null
    NetworkInterface.getByName(name)?.index
}.getOrNull()

object LocalRoutes {
    private val cache=LocalRouteCache{SystemClock.elapsedRealtime()}
    internal fun publish(record:DiscoveryRecord)=cache.publish(record)
    internal fun clear()=cache.clear()
    fun addresses(host:String)=cache.addresses(host)

    // Called by the transport on a worker thread. Android 9's platform DNS
    // resolver need not resolve .local, so re-browse after cache expiry.
    fun resolve(ctx:Context,host:String,timeoutMs:Long=3500L):List<InetAddress>{
        if(':' in host && host.matches(Regex("[0-9a-fA-F:]+"))){
            val ip=runCatching{InetAddress.getByName(host)}.getOrNull()
            if(ip is Inet6Address && ip.isLinkLocalAddress)
                return listOfNotNull(scopedAddress(ip){scopeIndex(ctx)})
            return emptyList()
        }
        val name=host.removeSuffix(".").lowercase()
        if(!name.endsWith(".local"))return emptyList()
        addresses(name).takeIf{it.isNotEmpty()}?.let{return it}
        if(timeoutMs<=0 || Looper.myLooper()==Looper.getMainLooper())return emptyList()
        val available=CountDownLatch(1)
        val lookup=Discovery(ctx){if(name in it.names&&addresses(name).isNotEmpty())available.countDown()}
        try {
            lookup.start()
            if(addresses(name).isEmpty())available.await(timeoutMs,TimeUnit.MILLISECONDS)
        } catch(_:InterruptedException){
            Thread.currentThread().interrupt()
        } finally { lookup.stop() }
        return addresses(name)
    }
}

// Login and the device page can overlap. All callers share one browse and one
// serial resolve queue, as Android 9 permits only one pending resolution.
internal class Discovery(ctx:Context,val found:(DiscoveryRecord)->Unit){
    private val app=ctx.applicationContext
    private var stopped=false
    private companion object {
        val clients=mutableSetOf<Discovery>()
        var session:Session?=null
    }
    fun start(fresh:Boolean=false){
        synchronized(clients){
            if(stopped || !clients.add(this))return
            val current=session
            if(current==null){
                // An explicit scan must not check the device that previously
                // occupied this address after a DHCP or Wi-Fi network change.
                if(fresh)LocalRoutes.clear()
                val next=Session(app)
                session=next
                next.start()
            }else current.replay(this)
        }
    }
    fun stop(){
        synchronized(clients){
            stopped=true
            if(clients.remove(this)&&clients.isEmpty()){
                val old=session
                session=null
                old?.stop()
            }
        }
    }

    private data class Candidate(val type:String,val info:NsdServiceInfo,val attempt:Int=0)

    @Suppress("DEPRECATION")
    private class Session(val ctx:Context){
        private val manager=ctx.getSystemService(NsdManager::class.java)
        private val lock=runCatching{
            ctx.getSystemService(WifiManager::class.java)?.createMulticastLock("DummyControl.discovery")
        }.getOrNull()
        private val listeners=mutableSetOf<Browse>()
        private val waiting=ArrayDeque<Candidate>()
        private var current:NsdManager.ResolveListener?=null
        private val resolved=linkedMapOf<Pair<String,String>,DiscoveryRecord>()
        fun replay(client:Discovery){resolved.values.forEach(client.found)}
        fun start(){
            runCatching{lock?.acquire()}
            for(type in listOf(ARM_SERVICE,HTTPS_SERVICE)){
                val listener=Browse(type)
                listeners+=listener
                runCatching{
                    checkNotNull(manager).discoverServices(type,NsdManager.PROTOCOL_DNS_SD,listener)
                }.onFailure{listeners-=listener}
            }
            checkListeners()
        }
        fun stop(){
            waiting.clear()
            listeners.toList().forEach{runCatching{manager?.stopServiceDiscovery(it)}}
            listeners.clear()
            if(Build.VERSION.SDK_INT>=34)current?.let{runCatching{manager?.stopServiceResolution(it)}}
            current=null
            runCatching{if(lock?.isHeld==true)lock.release()}
        }
        private fun checkListeners(){
            if(session===this && listeners.isEmpty()){
                session=null
                stop()
            }
        }
        private inner class Browse(val type:String):NsdManager.DiscoveryListener{
            override fun onDiscoveryStarted(type:String){}
            override fun onDiscoveryStopped(type:String)=finished()
            override fun onStartDiscoveryFailed(type:String,error:Int)=finished()
            override fun onStopDiscoveryFailed(type:String,error:Int)=finished()
            private fun finished(){
                synchronized(clients){listeners-=this;checkListeners()}
            }
            override fun onServiceLost(info:NsdServiceInfo){
                synchronized(clients){
                    waiting.removeAll{it.type==type&&it.info.serviceName==info.serviceName}
                    resolved.remove(type to info.serviceName.orEmpty())
                }
            }
            override fun onServiceFound(info:NsdServiceInfo){
                synchronized(clients){
                    if(session!==this@Session||this !in listeners||waiting.size>=32)return
                    if(type==HTTPS_SERVICE && !info.serviceName.orEmpty().contains("dummy",true))return
                    if(waiting.any{it.type==type&&it.info.serviceName==info.serviceName})return
                    val candidate=Candidate(type,info)
                    if(type==ARM_SERVICE)waiting.addFirst(candidate) else waiting.addLast(candidate)
                    resolveNext()
                }
            }
        }
        private fun resolveNext(){
            if(session!==this || current!=null)return
            val item=waiting.poll()?:return
            val resolver=object:NsdManager.ResolveListener{
                override fun onResolveFailed(info:NsdServiceInfo,error:Int){
                    synchronized(clients){
                        if(current!==this)return
                        current=null
                        // A pre-34 resolve from a just-closed scan may still be finishing.
                        if(error==NsdManager.FAILURE_ALREADY_ACTIVE&&item.attempt<3){
                            waiting.addFirst(item.copy(attempt=item.attempt+1))
                            Handler(Looper.getMainLooper()).postDelayed({synchronized(clients){resolveNext()}},300)
                        } else resolveNext()
                    }
                }
                override fun onServiceResolved(info:NsdServiceInfo){
                    val record=runCatching{
                        val ips=if(Build.VERSION.SDK_INT>=34)info.hostAddresses else listOfNotNull(info.host)
                        discoveryRecord(item.type,info.serviceName.orEmpty(),info.port,info.attributes,ips){
                            scopeIndex(ctx,if(Build.VERSION.SDK_INT>=33)info.network else null)
                        }
                    }.getOrNull()
                    synchronized(clients){
                        if(current!==this||session!==this@Session)return
                        current=null
                        if(record!=null){
                            LocalRoutes.publish(record)
                            resolved[item.type to item.info.serviceName.orEmpty()]=record
                            clients.toList().forEach{if(!it.stopped)it.found(record)}
                        }
                        resolveNext()
                    }
                }
            }
            current=resolver
            runCatching{checkNotNull(manager).resolveService(item.info,resolver)}
                .onFailure{current=null;resolveNext()}
        }
    }
}
