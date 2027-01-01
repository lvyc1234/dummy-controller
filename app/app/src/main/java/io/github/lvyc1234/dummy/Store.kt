package io.github.lvyc1234.dummy

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties.*
import android.util.Base64
import org.json.*
import java.security.KeyStore
import javax.crypto.*
import javax.crypto.spec.GCMParameterSpec

data class Device(val ip:String,val pin:String,val user:String)
class Store(ctx:Context){
    private val prefs=ctx.getSharedPreferences("dummy",Context.MODE_PRIVATE)
    fun history()=prefs.getStringSet("devices",emptySet()).orEmpty().mapNotNull{ip->
        val pin=prefs.getString("pin.$ip",null)?:return@mapNotNull null
        Device(ip,pin,prefs.getString("user.$ip","")!!)
    }.sortedBy{it.ip}
    private fun key():SecretKey {
        val alias="dummy.credentials.v1"
        val store=KeyStore.getInstance("AndroidKeyStore").apply{load(null)}
        return store.getKey(alias,null) as? SecretKey?:KeyGenerator.getInstance("AES","AndroidKeyStore").run{
            init(KeyGenParameterSpec.Builder(alias,PURPOSE_ENCRYPT or PURPOSE_DECRYPT)
                .setBlockModes(BLOCK_MODE_GCM).setEncryptionPaddings(ENCRYPTION_PADDING_NONE).build())
            generateKey()
        }
    }
    private fun Device.aad()="$ip/$pin/$user".toByteArray()
    fun password(d:Device)=runCatching {
        val b=Base64.decode(prefs.getString("secret."+d.ip,null)!!,Base64.NO_WRAP)
        val c=Cipher.getInstance("AES/GCM/NoPadding")
        c.init(Cipher.DECRYPT_MODE,key(),GCMParameterSpec(128,b,0,12))
        c.updateAAD(d.aad())
        String(c.doFinal(b,12,b.size-12),Charsets.UTF_8)
    }.getOrDefault("")
    fun save(d:Device,pw:String=""){
        val ip=d.ip
        val token=if(pw.isEmpty())null else {
            val c=Cipher.getInstance("AES/GCM/NoPadding")
            c.init(Cipher.ENCRYPT_MODE,key())
            c.updateAAD(d.aad())
            Base64.encodeToString(c.iv+c.doFinal(pw.toByteArray()),Base64.NO_WRAP)
        }
        prefs.edit().putStringSet("devices",history().map{it.ip}.toSet()+ip)
            .putString("pin.$ip",d.pin).putString("user.$ip",d.user).putString("secret.$ip",token).apply()
    }
    fun forget(ip:String){
        prefs.edit().putStringSet("devices",history().map{it.ip}.toSet()-ip)
            .remove("pin.$ip").remove("user.$ip").remove("secret.$ip").apply()
    }
    fun read()=runCatching{
        val a=JSONArray(prefs.getString("programs","[]"))
        List(a.length()){Program.parse(a.getJSONObject(it))}
    }.getOrDefault(emptyList())
    fun persist(programs:List<Program>){
        prefs.edit().putString("programs",JSONArray(programs.map{it.json()}).toString()).apply()
    }
}
