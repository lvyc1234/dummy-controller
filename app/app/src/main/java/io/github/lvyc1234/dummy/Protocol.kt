package io.github.lvyc1234.dummy

import org.json.JSONArray
import org.json.JSONObject
import kotlin.math.*

class Lines {
    private val buf=StringBuilder()
    fun accept(text:String, emit:(String)->Unit) {
        if(text.startsWith("@")) { emit(text); return }
        for(c in text) when(c) {
            '\r'->Unit
            '\n'->{val s=buf.toString().trim();buf.clear();if(s.isNotEmpty())emit(s)}
            else->{require(buf.length<512);buf.append(c)}
        }
    }
}
fun validField(x:String)=x.toByteArray().size in 1..64 && x.none{it in "\r\n\u0000"}
private fun canonicalIpv4(input:String):String? {
    if(input.length !in 7..15)return null
    val fields=input.split('.')
    if(fields.size!=4)return null
    val octets=fields.map{part->
        if(part.isEmpty()||part.length>3||part.any{it !in '0'..'9'}||
            part.length>1&&part[0]=='0')return null
        part.toIntOrNull()?.takeIf{it in 0..255}?:return null
    }
    // Reject unspecified, loopback, multicast and reserved address blocks.
    if(octets[0]==0||octets[0]==127||octets[0]>=224)return null
    return octets.joinToString(".")
}
fun validIp(ip:String)=canonicalIpv4(ip)!=null
fun canonicalHost(input:String):String? {
    val raw=input.trim()
    if(raw.isEmpty()||raw.length>255||'%' in raw)return null
    val bracketed=raw.startsWith("[")&&raw.endsWith("]")
    if(('[' in raw||']' in raw)&&(!bracketed||':' !in raw))return null
    val unwrapped=if(bracketed)raw.substring(1,raw.length-1) else raw
    if(':' in unwrapped){
        if(unwrapped.length>39||unwrapped.split(':').any{it.length>4}||
            unwrapped.any{it !in '0'..'9'&&it !in 'a'..'f'&&it !in 'A'..'F'&&it!=':'})return null
        val address=runCatching{java.net.InetAddress.getByName(unwrapped)}.getOrNull()
        if(address !is java.net.Inet6Address||address.isAnyLocalAddress||address.isLoopbackAddress||
            address.isLinkLocalAddress||address.isMulticastAddress)return null
        val bytes=address.address.map{it.toInt() and 255}
        if(bytes.take(10).all{it==0}&&bytes[10]==255&&bytes[11]==255)return null
        val words=List(8){i->(bytes[i*2] shl 8) or bytes[i*2+1]}
        var best=-1;var bestLen=1;var i=0
        while(i<8){
            if(words[i]!=0){i++;continue}
            var j=i;while(j<8&&words[j]==0)j++
            if(j-i>bestLen){best=i;bestLen=j-i}
            i=j
        }
        val out=StringBuilder();i=0
        while(i<8){
            if(i==best){out.append("::");i+=bestLen}
            else{
                if(i>0&&i!=best+bestLen)out.append(':')
                out.append(words[i].toString(16));i++
            }
        }
        return out.toString()
    }
    canonicalIpv4(unwrapped)?.let{return it}
    if(unwrapped.any{it.isDigit()}&&unwrapped.all{it.isDigit()||it=='.'})return null
    val dns=runCatching{java.net.IDN.toASCII(unwrapped,java.net.IDN.USE_STD3_ASCII_RULES).lowercase()}.getOrNull()?:return null
    if(dns.length>127||dns.endsWith('.')||dns.contains(".."))return null
    val labels=dns.split('.')
    if(labels.last().all{it in '0'..'9'})return null
    if(labels.any{it.isEmpty()||it.length>63||it.startsWith('-')||it.endsWith('-')})return null
    if(dns.endsWith(".local"))return dns.takeIf{labels.size==2}
    return dns.takeIf{labels.size>=2}
}
// Keep the original credential key on 443. An unbracketed IPv6 tail is never a port.
data class Endpoint(val host:String,val port:Int=443){
    val authority get()=(if(':' in host)"[$host]" else host)+if(port==443)"" else ":$port"
    val key get()=if(port==443)host else authority
}
internal fun portNumber(s:String)=s.takeIf{it.length in 1..5&&it.first()!='0'&&it.all{c->c in '0'..'9'}}
    ?.toIntOrNull()?.takeIf{it in 1..65535}
fun endpoint(input:String):Endpoint?{
    val source=input.trim()
    val url=source.startsWith("https://",true)||source.startsWith("wss://",true)
    val raw=if(url)source.substringAfter("://").removeSuffix("/") else source
    if(raw.length !in 1..263||raw.any{it.isWhitespace()||it in "/\\?#@%"})return null
    val split=when{
        raw.startsWith('[')->{
            val end=raw.indexOf(']')
            if(end<0)return null
            if(end==raw.lastIndex)-1 else if(raw[end+1]==':')end+1 else return null
        }
        raw.count{it==':'}==1->raw.indexOf(':')
        else->-1
    }
    val host=canonicalHost(if(split<0)raw else raw.take(split))?:return null
    if(url&&':' in host&&!raw.startsWith('['))return null
    val port=if(split<0)443 else portNumber(raw.substring(split+1))?:return null
    if(port==80)return null
    return Endpoint(host,port)
}
internal fun List<Device>.knownDevice(input:String):Device?{
    val target=endpoint(input)?:return null
    firstOrNull{it.ip==target.key}?.let{return it}
    return filter{endpoint(it.ip)?.host==target.host}.distinctBy{it.pin to it.user}.singleOrNull()
}
data class ExtraPorts(val http:Int,val https:Int,val httpOn:Boolean,val httpsOn:Boolean,
    val httpReady:Boolean=false,val httpsReady:Boolean=false){
    fun body():ByteArray{
        require(http in 1..65535&&https in 1..65535&&http!=https&&http!=80&&http!=443&&https!=80&&https!=443)
        return listOf(if(httpOn)1 else 0,if(httpsOn)1 else 0,http,https).joinToString("\n").toByteArray()
    }
}
fun normalizePin(raw:String)=raw.lowercase().filterNot{it==':'||it.isWhitespace()}
data class NetworkSummary(val ip4:String,val ip6:List<String>,val fixed4:Boolean,val fixed6:Boolean,
    val mdns:String,val domain:String,val discovering:Boolean,val ports:ExtraPorts?=null)
internal fun networkSummary(body:String):NetworkSummary{
    val data=JSONObject(body)
    val cfg=data.getJSONObject("profile")
    val v6=data.getJSONArray("ip6")
    require(v6.length()<=5)
    return NetworkSummary(data.getString("ip4"),List(v6.length()){v6.getString(it)},
        cfg.optString("ip4").isNotEmpty(),cfg.optString("ip6").isNotEmpty(),
        data.getString("mdns"),data.optString("domain"),data.optBoolean("discovery"),
        data.optJSONObject("ports")?.let{p->ExtraPorts(p.getInt("http"),p.getInt("https"),
            p.getBoolean("httpOn"),p.getBoolean("httpsOn"),p.getBoolean("httpReady"),p.getBoolean("httpsReady"))})
}
// travelMs describes the segment from the preceding sample. Zero means use the
// joint speed alone, as in manually taught points and older program files.
data class Point(val q:Q,val speed:Int,val waitMs:Int=0,val travelMs:Int=0){
    // The user's existing library can contain points outside the new hardware's
    // range. Keep those programs intact, then guard each playback on this arm.
    init {require(Robot.storable(q)&&speed in 1..100&&waitMs in 0..600000&&travelMs in 0..600000)}
    fun json()=JSONObject().put("joints",JSONArray(q)).put("speed",speed).put("waitMs",waitMs)
        .apply{if(travelMs>0)put("travelMs",travelMs)}
}
// Pre-existing recorded trajectories keep their original interchange format.
// Archived records cannot be executed or edited as ordinary programs.
data class Program(val name:String,val steps:List<Point>,val archived:Boolean=false,val five:Boolean=false){
    init {require(name.isNotBlank()&&name.length<=60&&steps.size<=2000&&(!five||archived))}
    fun json()=JSONObject().put("format",if(five)"dummy-control/5axis" else "dummy-control/1").put("name",name)
        .put("steps",JSONArray(steps.map{it.json()}))
        .apply{if(archived)put("fromAssist",true)}
    companion object {
        fun parse(obj:JSONObject):Program {
            val format=obj.getString("format")
            require(format=="dummy-control/1"||format=="dummy-control/5axis")
            val a=obj.getJSONArray("steps")
            require(a.length()<=2000)
            return Program(obj.getString("name"),List(a.length()){i->
                val p=a.getJSONObject(i)
                val j=p.getJSONArray("joints")
                require(j.length()==6)
                val travel=if(p.has("travelMs"))p.get("travelMs") as Int else 0
                Point(List(6){(j.get(it) as Number).toDouble()},p.get("speed") as Int,p.get("waitMs") as Int,travel)
            },if(obj.has("fromAssist"))obj.get("fromAssist") as Boolean else false,format=="dummy-control/5axis")
        }
    }
}
fun Q.axis(i:Int,value:Double)=mapIndexed{n,x->if(n==i)value else x}
fun Q.fit()=mapIndexed{i,x->x.coerceIn(Robot.lo[i],Robot.hi[i])}
fun Q.rounded()=map{round(it*100)/100}
fun guard(from:Q,to:Q,locks:Locks):String?=when{
    !Robot.legal(to)->"目标超出关节范围"
    locks.conflicts(from,to)->"与已锁定角度冲突，已取消"
    !Robot.safePath(from,to)->"路径靠近底座、地面或其他臂段"
    else->null
}
// Consume only displacement in this event. Excess displacement is never queued.
fun dragStep(from:Q,requested:Q,ms:Long,speed:Int)=
    Robot.step(from,requested.fit(),ms.coerceIn(0,65)*0.001,speed)

