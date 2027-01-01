package io.github.lvyc1234.dummy

import androidx.compose.runtime.*
import kotlin.math.abs

/** Signed motor turns per positive output turn. Only the controller applies the sign. */
internal data class Gears(val signed:List<Int>){
    init{require(signed.size==6&&signed.all{abs(it) in 1..100})}
    val ratios=signed.map{abs(it)}
    val csv=signed.joinToString(",")
    val directWrist get()=ratios[5]==1

    companion object {
        val original=Gears(listOf(50,-50,-50,-50,-50,-1))
        private val positive=Regex("[1-9][0-9]?|100")
        fun fromFields(values:List<String>,reverse:List<Boolean>):Gears?{
            if(values.size!=6||reverse.size!=6||!values.all(positive::matches))return null
            return Gears(values.mapIndexed{i,n->if(reverse[i])-n.toInt() else n.toInt()})
        }
    }
}

internal enum class GearState { SAFE,BUSY,UNSET,REBOOT,FAULT }

internal data class GearFrame(val revision:Long,val state:GearState,val gears:Gears){
    val active get()=revision>0&&(state==GearState.SAFE||state==GearState.BUSY)
    val writable get()=(state==GearState.SAFE||state==GearState.UNSET)&&revision<0xffffffffL
    fun command(target:Gears):String{
        require(writable&&(target!=gears||state==GearState.UNSET))
        return checkLine("#GEAR $revision ${target.csv} ISO")
    }
    companion object{
        fun checkLine(body:String)=body+" "+wireCrc(body).toString(16).uppercase().padStart(4,'0')
        fun parse(line:String):GearFrame?{
            if(line.length !in 20..64||line.any{it !in ' '..'~'})return null
            val p=line.split(' ')
            if(p.size!=5||p[0]!="GEAR1"||line!=checkLine(line.substringBeforeLast(' ')))return null
            val rev=p[1].toLongOrNull()?.takeIf{it in 0L..0xffffffffL&&it.toString()==p[1]}?:return null
            val state=GearState.entries.firstOrNull{it.name==p[2]}?:return null
            if(state==GearState.UNSET&&rev!=0L||state in setOf(GearState.SAFE,GearState.REBOOT)&&rev==0L)return null
            val signed=p[3].split(',').map{v->
                v.toIntOrNull()?.takeIf{abs(it) in 1..100&&it.toString()==v}?:return null
            }
            if(signed.size!=6)return null
            return GearFrame(rev,state,Gears(signed))
        }
    }
}

/** One command in flight. Queries, saves, and readback are distinct; a
 * disconnected or timed out write must never become a repeated write. */
internal class GearLink(private val send:(String)->Boolean,private val finished:()->Unit){
    private enum class Op { IDLE,VERSION,READ,SAVE,VERIFY }
    private var pending by mutableStateOf(Op.IDLE)
    private var since=0L
    private var expected:GearFrame?=null
    private var required by mutableStateOf(false)
    var version by mutableIntStateOf(0)
        private set
    var knownLegacy by mutableStateOf(false)
        private set
    var frame by mutableStateOf<GearFrame?>(null,referentialEqualityPolicy())
        private set
    var message by mutableStateOf("")
        private set
    var serial by mutableIntStateOf(0)
        private set
    val busy get()=pending!=Op.IDLE
    val writing get()=pending==Op.SAVE||pending==Op.VERIFY
    val allowed get()=!busy&&(!required||frame?.active==true)
    val reference get()=allowed&&(frame==null||frame?.gears==Gears.original)
    val configured get()=required
    fun reset(){
        version=0;serial++;pending=Op.IDLE;frame=null;message="";required=false;expected=null;knownLegacy=false
    }
    fun invalidateWrite(){
        serial++
        if(frame?.writable==true)frame=frame?.copy(state=GearState.BUSY)
    }
    private fun issue(op:Op,t:Long,cmd:String){
        pending=op;since=t
        message=when(op){
            Op.VERSION->"正在核对主控版本…"
            Op.SAVE->"正在写入主控，请保持供电…"
            Op.VERIFY->"已收到保存回执，正在回读六轴…"
            else->"正在读取主控传动配置…"
        }
        if(!send(cmd)&&pending==op)fail("未发送，请检查连接")
    }
    private fun end(result:String,next:GearFrame?=null){
        frame=next;message=result;expected=null;pending=Op.IDLE
        serial++
        finished()
    }
    private fun fail(reason:String){
        if(pending!=Op.VERSION)required=true
        val status=if(writing)"写入结果待核实。保持动力隔离，重新读取，勿重复写入。" else reason
        end(status)
    }
    fun read(t:Long){
        if(busy)return
        if(required)issue(Op.READ,t,"?GEAR") else issue(Op.VERSION,t,"?REF")
    }
    fun save(base:GearFrame,target:Gears,confirmed:Boolean,t:Long):Boolean{
        if(busy||!confirmed||frame!==base||!base.writable||
            base.state!=GearState.UNSET&&base.gears==target)return false
        expected=GearFrame(base.revision+1,GearState.REBOOT,target)
        issue(Op.SAVE,t,base.command(target))
        return true
    }
    fun tick(t:Long){
        if(busy&&t-since !in 0L..timeout())fail(when(pending){
            Op.VERSION->"未识别主控版本，传动配置需主控 1.0.21 起支持。"
            else->"未收到有效配置，请核对主控与无线桥版本后重新读取。"
        })
    }
    private fun timeout()=if(writing)3500L else 1400L
    fun receive(line:String,t:Long):Boolean{
        val info=line.startsWith("REF1 ")
        val report=line.startsWith("GEAR1 ")
        val error=line.startsWith("error GEAR")
        if(!busy)return report
        if(!report&&!error&&(!info||pending!=Op.VERSION)&&
            line!="@rejected"&&line!="@uart_error")return false
        if(t-since !in 0L..timeout()){tick(t);return true}
        if(line=="@rejected"||line=="@uart_error"||error){
            fail(if(line=="@rejected")"无线桥未识别此查询，请核对固件版本。" else "主控拒绝或通信异常，请重新读取。")
            return true
        }
        if(pending==Op.VERSION){
            if(!info)return true
            val ref=try{RefInfo.fromUsb(line)}catch(_:Notice){null}
            version=if(ref?.valid==true)refVersion(ref.version) else 0
            when{
                ref==null||!ref.valid->{required=true;fail("主控状态异常，请核对运行版本。")}
                refVersion(ref.version)<1_000_021->{
                    knownLegacy=true
                    end("主控 ${ref.version} 使用固定传动参数，配置需升级至 1.0.21 或以上。")
                }
                else->{knownLegacy=false;required=true;issue(Op.READ,t,"?GEAR")}
            }
            return true
        }
        val data=GearFrame.parse(line)
        when{
            data==null->fail("配置格式或校验码错误，请重新读取。")
            pending==Op.READ->end("",data)
            data!=expected->fail("与写入目标不符")
            pending==Op.SAVE->issue(Op.VERIFY,t,"?GEAR")
            pending==Op.VERIFY->end("已回读核对六轴，配置与写入值一致。",data)
            else->return false
        }
        return true
    }
}
