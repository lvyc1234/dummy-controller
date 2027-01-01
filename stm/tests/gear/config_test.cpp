// Real USB/UART handlers and motion code. Only CAN, flash and the clock are simulated.
#define main control_test_main
#include "../speed/control_test.cpp"
#undef main
#include "instances/gear_store.hpp"
#include "instances/gear_wire.h"

static std::string crcLine(const std::string& s){
    char crc[7];
    std::snprintf(crc,sizeof(crc)," %04X",unsigned(gear_crc(s.data(),s.size())));
    return s+crc;
}
static const std::string setup="#GEAR 0 50,-50,-50,-50,-50,-30 ISO 56E3";
static const std::string second=crcLine("#GEAR 1 -40,20,-25,60,15,30 ISO");
static void boot(){
    dummy.RefReady=false;
    dummy.Init();
    dummy.RefReady=true;
    frames.clear();
}
static void inactive(){
    feedback(home);
    CHECK(send("!START").find("error")==0);
    dummy.SetEnable(true);
    CHECK(!dummy.IsEnabled()&&!dummy.StartCalibration()&&!dummy.RefNativeEnter());
    CHECK(!dummy.MoveJ(0,0,90,0,0,0));
    CHECK(send(move)=="error J6 rejected\r\n");
    CHECK(frames.empty());
}
static void checkSession(){
    ticks=1000;bootInfo={0,TEST_REF_CODE,TEST_REF_CODE-1,0,false};
    boot();
    CHECK(dummy.RefSelfTest());
    CHECK(send("?GEAR",uart)=="GEAR1 0 UNSET 50,-50,-50,-50,-50,-30 E119\r\n");
    CHECK(send("?GEAR",usb)==uart.text);
    CHECK(send(setup+"0").find("error GEAR FORMAT")==0);
    CHECK(send(setup.substr(0,setup.size()-1)+"2").find("error GEAR FORMAT")==0);
    CHECK(send(crcLine("#GEAR 0 50,-50,-50,-50,-50,0 ISO")).find("error GEAR FORMAT")==0);
    CHECK(send(crcLine("#GEAR 0 50,-50,-50,-50,-50,101 ISO")).find("error GEAR FORMAT")==0);
    CHECK(send(second).find("error GEAR STALE")==0);
    bootInfo.trial=true;
    CHECK(send(setup).find("error GEAR BUSY")==0);
    bootInfo.trial=false;
    inactive();
    CHECK(send("?GEAR").find("GEAR1 0 BUSY ")==0);
    CHECK(send(setup).find("error GEAR BUSY")==0);
    fragment(usb,setup.substr(0,9));
    CHECK(send("!DISABLE",uart)=="Disabled ok\r\n");
    usb.text.clear();
    fragment(usb,setup.substr(9)+"\n");
    CHECK(usb.text.find("error GEAR STALE")==0);
    usb.text.clear();
    fragment(usb,setup.substr(0,9));
    ticks+=501;
    fragment(usb,setup.substr(9)+"\n");
    CHECK(usb.text.find("error motion expired")==0);
    frames.clear();
    CHECK(send(setup,uart)=="GEAR1 1 REBOOT 50,-50,-50,-50,-50,-30 B34D\r\n");
    CHECK(send("?GEAR",usb)==uart.text);
    CHECK(send(setup).find("error GEAR STALE")==0);
    CHECK(send(second).find("error GEAR BUSY")==0);
    inactive();
    boot();
    CHECK(send("?GEAR")==crcLine("GEAR1 1 SAFE 50,-50,-50,-50,-50,-30")+"\r\n");
    CHECK(send(crcLine("#GEAR 1 50,-50,-50,-50,-50,-30 ISO"))==
          crcLine("GEAR1 1 SAFE 50,-50,-50,-50,-50,-30")+"\r\n");
    CHECK(!dummy.RefNativeEnter()&&!dummy.StartCalibration());
    CHECK(send("!START").find("error")==0); // need fresh post-boot readings
    feedback(home);
    CHECK(send("!START")=="Started ok\r\n");
    CHECK(send("#ZG REFERENCE").find("error unsupported")==0);
    CHECK(send(second).find("error GEAR BUSY")==0);
    CHECK(send("&0,0,90,0,0,12,10")=="15\r\n");
    process();
    frames.clear();
    dummy.TransmitTarget();
    CHECK(frames.size()==6&&near(frames[5].position,-1.f)&&near(frames[5].velocity,.6f));
    CHECK(send("!STOP")=="Stopped ok\r\n");
    CHECK(send(second).find("error GEAR BUSY")==0);
    CHECK(send("!DISABLE")=="Disabled ok\r\n");
    frames.clear();
    CHECK(send(second)==crcLine("GEAR1 2 REBOOT -40,20,-25,60,15,30")+"\r\n");
    CHECK(dummy.motorJ[6]->inverseDirection && dummy.motorJ[1]->reduction==50);
    inactive();
    boot();
    CHECK(send("?GEAR",uart)==crcLine("GEAR1 2 SAFE -40,20,-25,60,15,30")+"\r\n");
    const int map[6]={-40,20,-25,60,15,30};
    for(int j=0;j<6;++j){
        const auto& m=*dummy.motorJ[j+1];
        CHECK(m.inverseDirection==(map[j]<0));
        CHECK(m.reduction==std::abs(map[j]));
        CHECK(near(m.AngleTurns(dest[j]-zero[j],false),(dest[j]-zero[j])*map[j]/360.f));
        dummy.motorJ[j+1]->UpdateAngleCallback((dest[j]-zero[j])*map[j]/360.f,true);
        dummy.UpdateJointAnglesCallback(j+1);
        CHECK(near(dummy.currentJoints.a[j],dest[j]));
    }
    gear::store::simulated().remaining=3;
    auto fail=crcLine("#GEAR 2 50,-50,-50,-50,-50,-1 ISO");
    CHECK(send(fail).find("error GEAR FLASH")==0);
    inactive();
    boot();
    CHECK(send("?GEAR").find("GEAR1 0 FAULT ")==0);
    inactive();
    CHECK(!mutexDepth&&!irqDepth&&!resetTriggered&&!rebootRequested);
}
int main(){
    try{
        checkSession();
        std::cout<<"PASS gear commissioning and reboot, "<<checks<<" checks\n";
        return 0;
    }catch(const std::exception& e){
        std::cerr<<e.what()<<" usb="<<usb.text<<" uart="<<uart.text<<"\n";
        return 1;
    }
}
