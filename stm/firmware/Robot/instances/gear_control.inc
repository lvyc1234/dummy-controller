// The same mapping drives absolute CAN targets and encoder feedback. It never
// changes under a running CAN ISR. A write is committed for the next boot only.
#include "gear_store.hpp"
#include "gear_wire.h"

namespace {
gear::Config gearMap{};
gear::Stored gearState=gear::Stored::Fault;
bool gearPending=false;
bool gearLegacy=false;

bool sameAxes(const gear::Config& a,const gear::Config& b) {
    return !memcmp(a.axis,b.axis,sizeof(a.axis));
}
}

void DummyRobot::LoadGears() {
    MotionLock lock(motionMutex);
    if(!lock || isEnabled || RefReady) return;
#if defined(REF_LEGACY_GEAR_FIXTURE) && !defined(STM32F405xx)
    gear::Config seed;
    if(gear::load(seed)==gear::Stored::Empty) {
        seed.revision=1;
        seed.axis[5]=-1;
        gear::save(seed);
    }
#endif
    gearState=gear::load(gearMap);
    gearPending=false;
    gear::Config baseline;
    baseline.axis[5]=-1;
    gearLegacy=sameAxes(gearMap,baseline);
    Critical section;
    for(unsigned i=0;i<6;++i){
        const int value=gearMap.axis[i];
        auto& m=*motorJ[i+1];
        m.inverseDirection=value<0;
        m.reduction=uint8_t(value<0 ? -value : value);
        m.angle=0;
        m.state=CtrlStepMotor::STOP;
        receivedTick[i]=0;
    }
    // Communication can be online before Init. Never accept a position
    // decoded under the constructor mapping as part of the new six samples.
    receivedMask=0;
    jointsStateFlag=0;
    runtime.positions=0;
    currentJoints=targetJoints=initPose;
}

bool DummyRobot::GearReady() const {
    return gearState==gear::Stored::Valid && !gearPending;
}

bool DummyRobot::LegacyGear() const {return GearReady() && gearLegacy;}

bool DummyRobot::GearCommand(const char* cmd,StreamSink& reply,uint32_t lineEpoch) {
    const bool query=!strcmp(cmd,"?GEAR");
    gear::Config next;
    if(!query && !gear_parse_write(cmd,strlen(cmd),&next.revision,next.axis)) {
        Respond(reply,"error GEAR FORMAT");
        return true;
    }
    MotionLock lock(motionMutex);
    if(!lock){Respond(reply,"error GEAR BUSY");return true;}
    ref_boot_info_t info{};
    // A software STOP sends a hold, not a hardware disable. After receiving
    // positions or allowing any drive command we need an explicit disable.
    // A cold, fully isolated controller can be configured without CAN nodes.
    const bool writable=RefReady && !isEnabled && !gearNeedsDisable && !nativeUsers &&
        !RefMotionBlocked() && !busError && !runtime.dceIncomplete &&
        commandHandler.Empty() &&
        (disableSent || !receivedMask) && ref_boot_info(&info) && !info.trial;
    if(!query){
        if(lineEpoch!=commandHandler.Epoch() || next.revision!=gearMap.revision){
            Respond(reply,"error GEAR STALE");return true;
        }
        if(!writable || gearPending || gearState==gear::Stored::Fault){
            Respond(reply,"error GEAR BUSY");return true;
        }
        if(gearState==gear::Stored::Empty || !sameAxes(next,gearMap)){
            if(next.revision>=gear::store::capacity){
                Respond(reply,"error GEAR FULL");return true;
            }
            ++next.revision;
            commandHandler.ClearFifo();
            RefCancel();
            // No drive CAN writes, no automatic reboot and no runtime
            // reinterpretation of the current angles, even on flash failure.
            gearState=gear::Stored::Fault;
            if(!gear::save(next) || gear::load(gearMap)!=gear::Stored::Valid ||
               gearMap.revision!=next.revision || !sameAxes(gearMap,next)){
                Respond(reply,"error GEAR FLASH");return true;
            }
            gearPending=true;
            gearState=gear::Stored::Valid;
        }
    }
    const char *state=gearState==gear::Stored::Fault ? "FAULT" :
        gearPending ? "REBOOT" : !writable ? "BUSY" :
        gearState==gear::Stored::Empty ? "UNSET" : "SAFE";
    char prefix[72];
    const auto& a=gearMap.axis;
    const int n=snprintf(prefix,sizeof(prefix),"GEAR1 %lu %s %d,%d,%d,%d,%d,%d",
        (unsigned long)gearMap.revision,state,a[0],a[1],a[2],a[3],a[4],a[5]);
    if(n<=0 || unsigned(n)>=sizeof(prefix)) Respond(reply,"error GEAR LENGTH");
    else Respond(reply,"%s %04X",prefix,unsigned(gear_crc(prefix,size_t(n))));
    return true;
}
