package io.github.lvyc1234.dummy

import java.net.Inet4Address
import java.net.Inet6Address
import java.net.InetAddress

internal const val ARM_SERVICE="_dummy-arm._tcp."
internal const val HTTPS_SERVICE="_https._tcp."

// DNS-SD is an address hint only. The transport still verifies the device key and SAN.
internal data class DiscoveryRecord(
    val id:String?,
    val names:List<String>,
    val routes:List<InetAddress>,
    val literals:List<String>
)

private val deviceId=Regex("[0-9a-f]{12}")
private val localName=Regex("[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\\.local")
private fun localLabel(name:String)=name.removeSuffix(".").lowercase().takeIf(localName::matches)

internal fun scopedAddress(address:InetAddress,interfaceIndex:()->Int?):InetAddress? {
    if(address.isAnyLocalAddress||address.isLoopbackAddress||address.isMulticastAddress)return null
    if(address is Inet6Address && address.isLinkLocalAddress && address.scopeId<=0){
        val index=interfaceIndex()?.takeIf{it>0}?:return null
        return Inet6Address.getByAddress(null,address.address,index)
    }
    return address
}

internal fun discoveryRecord(
    type:String,serviceName:String,port:Int,txt:Map<String,ByteArray?>,
    addresses:List<InetAddress>,interfaceIndex:()->Int?={null}
):DiscoveryRecord? {
    if(port!=443)return null
    val names=linkedSetOf<String>()
    var id:String?=null
    when(type){
        ARM_SERVICE->{
            val fields=txt.mapKeys{it.key.lowercase()}
            fun field(key:String)=fields[key]?.toString(Charsets.US_ASCII)
            if(field("path")!="/ws"||field("v")!="3")return null
            id=field("id")?.takeIf(deviceId::matches)?:return null
            val expected="dummy-${id.takeLast(6)}.local"
            val host=if("host" in fields)field("host")?.let(::localLabel)?:return null else expected
            names+=host
            // The device certificate includes its stable factory name too.
            // Keep that route hint when a configured .local alias is active.
            names+=expected
            field("alias")?.let(::localLabel)?.let{names+=it}
        }
        HTTPS_SERVICE->if(!serviceName.contains("dummy",ignoreCase=true))return null
        else->return null
    }
    val routes=addresses.mapNotNull{scopedAddress(it,interfaceIndex)}.distinct().sortedBy{
        when{
            it is Inet4Address->0
            it.isLinkLocalAddress->2
            else->1
        }
    }
    if(routes.isEmpty())return null
    // A naked link-local v6 literal would lose the interface selected by NSD.
    val literals=routes.filterNot{it is Inet6Address && it.isLinkLocalAddress}
        .mapNotNull{it.hostAddress?.substringBefore('%')?.let(::canonicalHost)}.distinct()
    if(literals.isEmpty()&&names.isEmpty())return null
    return DiscoveryRecord(id,names.toList(),routes,literals)
}

// Keep each device's current complete RR set together. If two devices claim one
// alias, that alias stops resolving instead of mixing their addresses.
internal class LocalRouteCache(private val now:()->Long){
    private data class Entry(val record:DiscoveryRecord,val expires:Long)
    private val entries=linkedMapOf<String,Entry>()
    @Synchronized fun clear(){entries.clear()}
    private fun prune(){
        val t=now()
        entries.values.removeAll{it.expires<=t}
    }
    @Synchronized fun addresses(host:String):List<InetAddress>{
        val name=localLabel(host)?:return emptyList()
        prune()
        return entries.values.singleOrNull{name in it.record.names}?.record?.routes.orEmpty().toList()
    }
    @Synchronized fun publish(record:DiscoveryRecord):List<String>{
        val id=record.id?:return record.literals
        prune()
        entries.remove(id)
        if(entries.size>=32)entries.remove(entries.keys.first())
        entries[id]=Entry(record,now()+60_000)
        return record.names.filter{addresses(it).isNotEmpty()}+record.literals
    }
}

// A DNS-SD record describes one device even if it has several routable names
// and addresses. Only a successful pinned TLS probe confirms an exact host.
// Never copy a verified key, password or login to an advertised alias.
internal class DiscoveryResults(private val saved:Set<String>,paired:Set<String>){
    private val expected=saved+paired
    private val records=linkedMapOf<String,DiscoveryRecord>()
    private data class Probe(val spki:String,val peer:InetAddress?)
    private val probes=linkedMapOf<String,Probe>()
    fun advertise(record:DiscoveryRecord){
        records[record.id?:record.literals.first()]=record
    }
    fun confirm(host:String,spki:String,peer:InetAddress?){
        if(host in expected)probes[host]=Probe(spki,peer)
    }
    fun confirmedPin(host:String)=probes[host]?.spki
    fun visible(resolvable:(String)->Boolean={true}):Set<String>{
        val arms=records.values.filter{it.id!=null}
        val names=arms.flatMap{it.names}.groupingBy{it}.eachCount()
        fun usable(host:String)=!host.endsWith(".local")||
            ((names[host]?:0)<=1&&resolvable(host))
        val verified=probes.filterKeys(::usable)
        // Prefer the address with a saved login when an imported certificate,
        // another saved address and the mDNS record all refer to the same arm.
        val result=verified.keys.sortedBy{it !in saved}
            .distinctBy{verified.getValue(it).spki}.toCollection(linkedSetOf())
        val peers=verified.values.mapNotNull{it.peer}.toSet()
        val announced=arms.flatMap{it.literals}.toSet()
        for(record in records.values){
            if(record.id==null&&record.literals.any{it in announced})continue
            val hosts=record.names+record.literals
            if(hosts.any{it in verified}||record.routes.any{it in peers})continue
            hosts.firstOrNull{it !in expected&&usable(it)}?.let{result+=it}
        }
        return result
    }
}
