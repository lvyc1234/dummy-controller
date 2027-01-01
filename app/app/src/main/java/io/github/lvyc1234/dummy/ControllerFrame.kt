package io.github.lvyc1234.dummy

// CRC-16/CCITT-FALSE over the ASCII body without the separator before the CRC.
internal fun wireCrc(text:String):Int{
    var crc=0xffff
    for(c in text){
        crc=crc xor (c.code shl 8)
        repeat(8){crc=((crc shl 1) xor (if(crc and 0x8000!=0)0x1021 else 0)) and 0xffff}
    }
    return crc
}

/** Missing bits are ordered J1 (bit 0) through J6 (bit 5). */
data class Arrival(val settled:Boolean,val recent:Boolean,val arrival:Int,val finish:Int,val session:Long)
data class ControllerFrame(val stamp:Long,val q:Q,val current:List<Int>,
                           val enabled:Boolean,val fresh:Boolean,val normal:Boolean,val rest:Arrival?) {
    fun elapsed(last:ControllerFrame)=(stamp-last.stamp) and 0xffffffffL
    companion object {
        fun parse(line:String):ControllerFrame?{
            if(line.length !in 43..190 || line.any{it !in ' '..'~'})return null
            val a=line.split(' ')
            if(a.size!=13||a[0]!="STATE1"||line!=GearFrame.checkLine(line.substringBeforeLast(' ')))return null
            fun uint(k:Int)=a[k].toLongOrNull()?.takeIf{it in 0..0xffffffffL && a[k]==it.toString()}
            val stamp=uint(1)?:return null
            val session=uint(2)?:return null
            if((3..7).any{a[it]!="0"&&a[it]!="1"})return null
            val enabled=a[3]=="1"
            val fresh=a[4]=="1"
            val normal=a[5]=="1"
            val recent=a[6]=="1"
            val settled=a[7]=="1"
            val missing=uint(8)?.takeIf{it<=63}?.toInt()?:return null
            val finish=uint(9)?.takeIf{it<=63}?.toInt()?:return null
            if(enabled&&session==0L || recent&&!enabled || settled&&(!recent||!fresh||missing!=0))return null
            fun vector(n:Int,bound:Int):List<Int>?{
                val items=a[n].split(',')
                if(items.size!=6)return null
                return items.map{v->v.toIntOrNull()?.takeIf{it in -bound..bound&&it.toString()==v}?:return null}
            }
            val q=vector(10,72500)?.map{it*.01}?:return null
            if(q.indices.any{q[it] !in Robot.refLo[it]-5..Robot.refHi[it]+5})return null
            return ControllerFrame(stamp,q,vector(11,10000)?:return null,enabled,fresh,normal,
                Arrival(settled,recent,missing,finish,session))
        }
    }
}
