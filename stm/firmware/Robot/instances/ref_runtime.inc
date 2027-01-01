// Included by dummy_robot.cpp to share the motion mutex and the same physical instance.
#include "ref_boot.h"
#include <cstdio>
namespace {
constexpr char tag[] = "DMYREF01:" REF_VERSION;
#include "gear_wire.h"
// A passive snapshot of normal motion. Queries never consume samples or issue setpoints.
struct Frame {
    uint32_t now{},age{};
    float q[6]{},ma[6]{};
    bool fresh{};
};
#include "wrist_jog_log.hpp"
struct RefRuntime {
    uint32_t lastTick{},resetAt{},stillSince{},stableAt{},session{};
    bool stationary{},busFault{};
    Frame frame{};
    // A boot-scoped measurement, never an input to any motor command.
    struct Offset {
        volatile uint32_t replies{};
        volatile int32_t value{};
        volatile bool listening{}, malformed{};
        uint32_t when{}, lastRx{};
        int32_t first{};
        unsigned tries{}, matched{};
        bool closed{}, conflict{};
    } offset;
    WristJogLog jog{};
    // Ctrl-Step-STM32-fw2.bin (SHA256 328c7b8a...74b155d0), node 6 default.
    // Status records the last CAN transaction, never an EEPROM/driver readback.
    static constexpr uint32_t gains[4]={200,80,3,2};
    uint32_t disableTx{};
    const char* dceStatus="NONE";
    unsigned dceCount{};
    StreamSink* dceArm{};
    bool dceIncomplete{};
    volatile uint32_t maTick[6]{}, maSequence[6]{};
    volatile unsigned maBad{};
    unsigned pollGroup{};
    uint32_t posAge[6]{}, maAge[6]{};
    float ma[6]{}, stableQ[6]{};
    volatile unsigned currents{}, positions{}, maSeen{};
    volatile uint32_t wristReplies{};
    uint32_t sampledWristReplies{},sampledWristCurrents{};
    bool sampledWristDone{};
    uint32_t wristSent{}, wristSentAt{};
    float wristPosition{}, wristVelocity{};
} runtime;
void formatVer(char *dest,uint32_t version){
    if (!version) { strcpy(dest,"-"); return; }
    snprintf(dest,16,"%lu.%lu.%lu",(unsigned long)(version/1000000u),
             (unsigned long)(version/1000u%1000u),(unsigned long)(version%1000u));
}
}
bool DummyRobot::RefMotionBlocked() const {
    return maintenance || calibration || calibrationFault || runtime.busFault;
}
bool DummyRobot::RefSettled() const {
    return jointsStateFlag==0x7e && !firstBatch && commandHandler.Empty();
}
bool DummyRobot::RefSelfTest() const {
    ref_boot_info_t info{};
    char v[16]{};
    if(!ref_boot_info(&info)) return false;
    formatVer(v,info.version);
    return motionMutex && commandHandler.Available() && !strcmp(v,tag+9) && !isEnabled &&
           !calibration && !maintenance && ValidTarget(REST_POSE) &&
           StudioParserSelfTest();
}
bool DummyRobot::RefMaintenance() { return maintenance; }
bool DummyRobot::RefNativeEnter() {
    MotionLock lock(motionMutex);
    if(!lock || !LegacyGear() || !RefReady || RefMotionBlocked() || nativeUsers || runtime.dceIncomplete) return false;
    gearNeedsDisable=true;
    runtime.dceArm=nullptr;
    runtime.offset.closed=true;
    ++nativeUsers;
    return true;
}
void DummyRobot::RefNativeLeave() {
    MotionLock lock(motionMutex);
    if(lock && nativeUsers) --nativeUsers;
}
void DummyRobot::RefInvalidCurrent(uint8_t id) {
    if(id>=1 && id<=6) runtime.maBad |= 1u<<id;
}
void DummyRobot::RefWristOffset(int32_t counts, bool wellFormed) {
    auto& p=runtime.offset;
    if(!p.listening) return;
    if(!wellFormed) p.malformed=true;
    p.value=counts;
    ++p.replies;
}
void DummyRobot::RefCurrent(uint8_t id,float amps) {
    if(id<1 || id>6) return;
    if(!std::isfinite(amps) || fabsf(amps)>10.f) { RefInvalidCurrent(id); return; }
    auto& r=runtime;
    r.ma[id-1]=amps*1000.f;
    r.maTick[id-1]=HAL_GetTick();
    r.currents |= 1u<<id;
    r.maSeen |= 1u<<id;
    r.maBad &= ~(1u<<id);
    ++r.maSequence[id-1];
}
void DummyRobot::RefInvalidate() {
    // The calibration entry check already proved a continuous stationary window.
    // Do not restart that clock here or shorten the required interval.
    runtime.dceArm=nullptr;
}
void DummyRobot::RefCancel() {
    RefInvalidate();
    runtime.busFault=false;
}
bool DummyRobot::RefSnapshot(bool consume) {
    auto& r=runtime; auto& f=r.frame;
    Critical section;
    f.now=HAL_GetTick(); f.age=0;
    for(int i=0;i<6;++i){
        f.q[i]=currentJoints.a[i]; f.ma[i]=r.ma[i];
        uint32_t pos=f.now-receivedTick[i],cur=f.now-r.maTick[i];
        const unsigned bit=2u<<i;
        r.posAge[i]=(receivedMask&bit)?pos:UINT32_MAX;
        r.maAge[i]=(r.maSeen&bit)?cur:UINT32_MAX;
        if(pos>f.age) f.age=pos;
        if(cur>f.age) f.age=cur;
    }
    const bool valid=receivedMask==0x7e && r.maSeen==0x7e && !r.maBad && f.age<=50u;
    f.fresh=valid && r.positions==0x7e && r.currents==0x7e;
    r.sampledWristReplies=r.wristReplies;
    r.sampledWristCurrents=r.maSequence[5];
    r.sampledWristDone=motorJ[6]->state==CtrlStepMotor::FINISH;
    if(consume && f.fresh) { r.positions=0; r.currents=0; }
    return valid;
}
// Legacy drivers have no automatic CAN retransmission. Do not queue a burst of
// requests followed by 0x07: a lower-ID request can win over a pending reply.
// Split the 100 Hz sweep across the two 200 Hz control slots. Leave interrupts
// enabled. Wait for the addressed axis, never a previous sample or another ID.
void DummyRobot::RefPollCurrents() {
    auto& r=runtime;
    if(!RefReady || !isEnabled || calibration || commandMode==COMMAND_MOTOR_TUNING ||
       !FeedbackFresh()) return;
    const unsigned first=1+r.pollGroup;
    r.pollGroup^=1u;
    for(unsigned id=first;id<=6;id+=2) {
        CAN_TxHeaderTypeDef h{};
        h.StdId=(id<<7)|0x21; h.IDE=CAN_ID_STD; h.RTR=CAN_RTR_DATA; h.DLC=8;
        uint8_t b[8]{};
        const uint32_t before=r.maSequence[id-1];
        if(busError || !CanSendMessage(get_can_ctx(hcan),b,&h)){
            break;
        }
        CanWaitCurrent(r.maSequence[id-1],before);
    }
}
void DummyRobot::RefControlTick(){
    MotionLock lock(motionMutex);
    if(!lock) return;
    auto& r=runtime;
    uint32_t now=HAL_GetTick();
    if(maintenance) {
        if(now-r.resetAt>=250) ref_boot_request_update();
        return;
    }
    bool fault;
    { Critical section; fault=busError; busError=false; }
    if(fault || now-idleFrom>5000) r.dceArm=nullptr;
    if(calibration && calibrationStep==3) { CalibrationTick(now); return; }
    if(fault && (isEnabled || calibration)){
        commandHandler.EmergencyStop();
        r.busFault=true;
        return;
    }
    if(!calibration) RefPollCurrents();
    if(now-r.lastTick<9) return;
    r.lastTick=now;
    RefSnapshot(true);
    if(!r.jog.reason) {
        unsigned flags=(independent?1u:0u)|(measuredHold?2u:0u);
        for(unsigned j=0;j<5;++j)
            if(fabsf(targetJoints.a[j]-r.frame.q[j])>.05f)flags|=4u;
        const bool observe=isEnabled && !calibration && !fault && !nativeUsers &&
            commandMode!=COMMAND_MOTOR_TUNING && !RefMotionBlocked() &&
            motorJ[6]->reduction==1;
        r.jog.sample(r.frame,observe,targetJoints.a[5],r.wristSent,r.wristSentAt,
             r.wristPosition,r.wristVelocity,r.sampledWristReplies,r.sampledWristCurrents,
             r.sampledWristDone,r.posAge[5],r.maAge[5],flags);
    }
    if(!FeedbackFresh()){
        r.dceArm=nullptr;
        r.stationary=false;
        r.stillSince=now;
    } else if(now-r.stableAt>=50){
        bool still=r.stableAt && now-r.stableAt<=100;
        for(unsigned i=0;i<6;++i){
            if(fabsf(r.stableQ[i]-r.frame.q[i])>0.035f){
                still=false;
            }
            r.stableQ[i]=r.frame.q[i];
        }
        if(!still) r.stillSince=now;
        r.stationary=still && now-r.stillSince>=500;
        r.stableAt=now;
    }
    if(calibration){ CalibrationTick(now); return; }
}
// The bridge forwards only canonical commands. Two explicit console disables
// are required. The first is always just a disable. STOP, boot, native calls,
// queries, and ordinary enable/disable transitions never write gains.
void DummyRobot::ConsoleDisable(StreamSink& channel,uint32_t lineEpoch,bool expired) {
    MotionLock lock(motionMutex);
    if(!lock) return;
    auto& r=runtime;
    const uint32_t tx=CanDceTxCount(1);
    const bool eligible=
        LegacyGear() && !expired && lineEpoch==commandHandler.Epoch() && !isEnabled && !RefMotionBlocked() && !nativeUsers &&
        commandHandler.Empty() && !busError && RefReady && FeedbackFresh() &&
        r.stationary;
    const uint32_t elapsed=HAL_GetTick()-idleFrom;
    const bool apply=eligible && r.dceArm==&channel && disableSent &&
        tx-r.disableTx==1u && elapsed>=500 && elapsed<=5000;
    SetEnable(false);
    r.dceArm=(disableSent && eligible) ? &channel : nullptr;
    r.disableTx=tx;
    if(!apply || !disableSent) return;
    r.dceArm=nullptr;
    ref_boot_info_t info{};
    if(!ref_boot_info(&info) || info.trial) return;
    r.dceCount=0;
    r.dceStatus="DISABLE_TX";
    if(!CanDceWaitTx(1,tx) || busError) return;
    CAN_TxHeaderTypeDef h{};
    h.IDE=CAN_ID_STD;h.RTR=CAN_RTR_DATA;h.DLC=8;
    uint8_t data[8]{};
    auto* ctx=get_can_ctx(hcan);
    // Demand a new, zero commanded-current sample from the addressed board.
    // It cannot certify physical isolation or read back the gains.
    auto zeroCurrent=[&](){
        const uint32_t seq=r.maSequence[5];
        h.StdId=0x321;
        uint8_t request[8]{};
        if(!CanSendMessage(ctx,request,&h)) return false;
        CanWaitCurrent(r.maSequence[5],seq);
        Critical section;
        return r.maSequence[5]-seq==1u && !(r.maBad&64u) && r.ma[5]==0.f && !busError;
    };
    r.dceStatus="PROBE";
    if(!zeroCurrent()) return;
    r.dceIncomplete=true;
    r.dceStatus="INCOMPLETE";
    for(unsigned i=0;i<4;++i) {
        if(!FeedbackFresh() || busError || HAL_GetTick()-r.maTick[5]>40) return;
        h.StdId=0x317+i;
        const uint32_t before=CanDceTxCount(h.StdId);
        // All four values fit in byte 0. Bytes 1..7, including save, stay zero.
        data[0]=uint8_t(r.gains[i]);
        if(!CanSendMessage(ctx,data,&h) || !CanDceWaitTx(h.StdId,before) || busError) return;
        ++r.dceCount;
    }
    r.dceStatus="POST_PROBE";
    if(!zeroCurrent() || !FeedbackFresh()) return;
    r.dceIncomplete=false;
    r.dceStatus="TX_OK";
}

// Apply existing serial settings under the same lock as their validity check.
// A line that began before a cancellation cannot change mode, write a drive
// setting or restart a driver after recovery. Status reads do not enter here.
const char* DummyRobot::ConsoleConfigure(ConsoleSetting op,uint32_t value,uint32_t node,uint32_t lineEpoch) {
    MotionLock lock(motionMutex);
    if(!lock || !RefReady || RefMotionBlocked() || nativeUsers) return "error busy";
    if(!GearReady())return "error GEAR LOCKED";
    if(!LegacyGear() && (op!=ConsoleSetting::Mode || value==COMMAND_MOTOR_TUNING))
        return "error GEAR PROFILE";
    if(lineEpoch!=commandHandler.Epoch()) return "error motion expired";
    if(op==ConsoleSetting::Mode){
        if(value<COMMAND_TARGET_POINT_SEQUENTIAL || value>COMMAND_MOTOR_TUNING) return "error mode";
        SetCommandMode(value);
        return nullptr;
    }
    if(node<1 || node>6) return "error node";
    switch(op){
        case ConsoleSetting::Kp: motorJ[node]->SetDceKp(value);break;
        case ConsoleSetting::Ki: motorJ[node]->SetDceKi(value);break;
        case ConsoleSetting::Kd: motorJ[node]->SetDceKd(value);break;
        case ConsoleSetting::Reboot: motorJ[node]->Reboot();break;
        default:return "error setting";
    }
    return nullptr;
}

const char* DummyRobot::ConsoleStartAction(const char* cmd,uint32_t lineEpoch) {
    // Presets, calibration and enable do not go through the motion queue.
    // Validate the start of their ASCII line *under* the same recursive
    // mutex as the action to reject fragments that straddle a cancellation.
    MotionLock lock(motionMutex);
    if(!lock || !RefReady || RefMotionBlocked() || nativeUsers) return "error busy";
    if(!GearReady())return "error GEAR LOCKED";
    if(lineEpoch!=commandHandler.Epoch()) return "error motion expired";
    if(!strcmp(cmd,"!START")){
        SetEnable(true);
        return IsEnabled() ? "Started ok" : "error enable or feedback";
    }
    if(!strcmp(cmd,"!CALIBRATION"))
        return StartCalibration() ? "calibration started" : "error calibration";
    if(strcmp(cmd,"!HOME") && strcmp(cmd,"!RESET"))return "error invalid command";
    if(!IsEnabled())return "error disabled";
    return StartPreset(!strcmp(cmd,"!RESET")) ? "Started ok" : "error preset";
}

bool DummyRobot::RefCommand(const char* cmd,StreamSink& reply,uint32_t lineEpoch) {
    if(!strncmp(cmd,"?GEAR",5) || !strncmp(cmd,"#GEAR",5))
        return GearCommand(cmd,reply,lineEpoch);
    const bool query=!strcmp(cmd,"?REF"), update=!strcmp(cmd,"!REF UPDATE ISOLATED");
    const bool state=!strcmp(cmd,"?STATE"),wrist=!strcmp(cmd,"?J6DIAG");
    const bool log=!strcmp(cmd,"?J6LOG"),dce=!strcmp(cmd,"?J6DCE");
    if (!query && !update && !state && !wrist && !log && !dce) return false;
    auto& r=runtime;
    MotionLock lock(motionMutex);
    if(!lock){ Respond(reply,"REF1 ERR BUSY"); return true; }
    if(update && lineEpoch!=commandHandler.Epoch()){
        Respond(reply,"REF1 ERR BUSY"); return true;
    }
    if(state){
        // Capture the arrival mask, raw drive FINISH signals, and measurements
        // in the same critical section. No waiting, CAN reads, or format calls
        // with interrupts masked. A read cannot advance the sampling clock.
        Frame f{};
        unsigned arrived,done=0;
        bool valid;
        {
            Critical section;
            f.now=HAL_GetTick();
            arrived=(jointsStateFlag>>1)&63u;
            valid=receivedMask==0x7e && r.maSeen==0x7e && !r.maBad;
            for(unsigned i=0;i<6;++i){
                f.q[i]=currentJoints.a[i]; f.ma[i]=r.ma[i];
                if(f.now-receivedTick[i]>50u || f.now-r.maTick[i]>50u)valid=false;
                if(motorJ[i+1]->state==CtrlStepMotor::FINISH)done|=1u<<i;
            }
        }
        const bool recent=isEnabled && r.lastTick && f.now-r.lastTick<=20u;
        const bool settled=recent && valid && arrived==63u && !firstBatch && commandHandler.Empty();
        const bool normal=RefReady && !RefMotionBlocked() && !nativeUsers && !busError &&
                          GearReady() && commandMode!=COMMAND_MOTOR_TUNING;
        char line[178];
        int n=snprintf(line,sizeof(line),"STATE1 %lu %lu %u %u %u %u %u %u %u",
            (unsigned long)f.now,(unsigned long)r.session,unsigned(isEnabled),unsigned(valid),
            unsigned(normal),unsigned(recent),unsigned(settled),63u^arrived,63u^done);
        for(unsigned group=0;group<2;++group)for(unsigned i=0;i<6;++i){
            if(n<0 || size_t(n)>=sizeof(line)){Respond(reply,"error state length");return true;}
            const int written=snprintf(line+n,sizeof(line)-size_t(n),"%c%ld",i?',':' ',
                long(lroundf(group ? f.ma[i] : f.q[i]*100.f)));
            if(written<0){Respond(reply,"error state format");return true;}
            n+=written;
        }
        if(n<0 || size_t(n)>=sizeof(line))Respond(reply,"error state length");
        else Respond(reply,"%s %04X",line,unsigned(gear_crc(line,size_t(n))));
        return true;
    }
    if(log || dce){
        if(dce || !isEnabled){
            const unsigned armed=unsigned(r.dceArm==&reply && disableSent &&
                HAL_GetTick()-idleFrom<=5000 && CanDceTxCount(1)-r.disableTx==1u);
            // Read a frozen ordinary jog only after an explicit successful disable.
            if(log && r.jog.available() && disableSent &&
               !maintenance && !calibration && !nativeUsers){
                auto& j=r.jog;
                auto& i=j.cursor[reply.channelType==StreamSink::CHANNEL_TYPE_USB?0:1];
                const auto& a=j.at(i);
                const auto milli=[](float x){return long(lroundf(x*1000.f));};
                Respond(reply,"J6LOG1 DCE1 %s %u %u %u %u %u %u %u RAM NO_READBACK W2 %lu %u %u %s %ld %ld %ld %ld %ld %ld %u %u %lu %ld %ld %lu %lu %u %u %u",
                    r.dceStatus,r.dceCount,armed,unsigned(r.dceIncomplete),
                    unsigned(r.gains[0]),unsigned(r.gains[1]),unsigned(r.gains[2]),unsigned(r.gains[3]),
                    (unsigned long)j.origin,i,j.count,j.reason,milli(j.start),milli(j.first),
                    long(int32_t(a.at-j.origin)),milli(a.goal),milli(a.q),long(lroundf(a.ma)),
                    unsigned(a.posAge),unsigned(a.maAge),(unsigned long)a.tx,long(int32_t(a.turns*51200.f)),
                    long(lroundf(a.rps*1000000.f)),(unsigned long)a.rx,(unsigned long)a.ci,
                    unsigned(a.done),unsigned(a.txAge),unsigned(a.flags));
                i=(i+1)%j.count;
                return true;
            }
            if(log){
                // X1 is unchanged. Optional H1 samples the legacy node's READ
                // command 0x24 only on explicit requests before first enable.
                // The mutex also excludes concurrent enable and maintenance.
                char tagH[40]{};
                auto& p=r.offset;
                if(!p.closed && !disableSent && !lastEnable && !r.wristSent &&
                   !isEnabled && RefReady && !RefMotionBlocked() &&
                   !nativeUsers && !busError && !r.dceArm && !r.dceIncomplete &&
                   !r.maSeen && !r.maBad && !r.maSequence[5] &&
                   lineEpoch==commandHandler.Epoch() && commandHandler.Empty() &&
                   commandMode==COMMAND_TARGET_POINT_INTERRUPTABLE &&
                   LegacyGear() && motorJ[6]->reduction==1 && r.stationary && FeedbackFresh()) {
                    const uint32_t now=HAL_GetTick();
                    if(!p.conflict && p.matched<3 && p.tries<6 &&
                       (!p.tries || (now-p.when>=150u && r.wristReplies!=p.lastRx))) {
                        ++p.tries;p.when=now;p.lastRx=r.wristReplies;
                        CAN_TxHeaderTypeDef h{};
                        h.StdId=0x324;h.IDE=CAN_ID_STD;h.RTR=CAN_RTR_DATA;h.DLC=8;
                        uint8_t request[8]{};
                        const uint32_t before=p.replies;
                        { Critical guard;p.malformed=false;p.listening=true; }
                        const bool sent=CanSendMessage(get_can_ctx(hcan),request,&h);
                        if(sent) CanWaitCurrent(p.replies,before);
                        { Critical guard;p.listening=false; }
                        const uint32_t replies=p.replies-before;
                        if(replies>1 || p.malformed || busError) p.conflict=true;
                        if(!p.conflict && sent && replies==1 && HAL_GetTick()-now<=3u){
                            const int32_t n=p.value;
                            if(p.matched && n!=p.first) p.conflict=true;
                            else {p.first=n; ++p.matched;}
                        }
                    }
                    if(p.matched==3 && !p.conflict)
                        snprintf(tagH,sizeof(tagH)," H1 %u 3 %ld",p.tries,long(p.first));
                    else snprintf(tagH,sizeof(tagH)," H1 %u %u %s",p.tries,p.matched,
                                  p.conflict?"ERR":p.tries==6?"TIMEOUT":"NA");
                }
                // -1 means absent or invalid, nonnegative ages saturate at 999999 ms.
                uint32_t t,rx,cur;
                long ages[6],ageI;
                float q,ma;
                bool finished;
                {
                    Critical section;
                    t=HAL_GetTick();
                    const auto age=[t](uint32_t v){return long(t-v>999999u?999999u:t-v);};
                    for(unsigned j=0;j<6;++j)
                        ages[j]=(receivedMask&(2u<<j))?age(receivedTick[j]):-1L;
                    rx=r.wristReplies;cur=r.maSequence[5];
                    q=currentJoints.a[5];ma=r.ma[5];
                    ageI=((r.maSeen&64u)&&!(r.maBad&64u))?age(r.maTick[5]):-1L;
                    finished=motorJ[6]->state==CtrlStepMotor::FINISH;
                }
                Respond(reply,"J6LOG1 DCE1 %s %u %u %u %u %u %u %u RAM NO_READBACK X1 %lu %u %ld,%ld,%ld,%ld,%ld,%ld %lu %ld %u %lu %ld %ld %lu %ld%s",
                    r.dceStatus,r.dceCount,armed,unsigned(r.dceIncomplete),
                    unsigned(r.gains[0]),unsigned(r.gains[1]),unsigned(r.gains[2]),unsigned(r.gains[3]),
                    (unsigned long)t,unsigned(disableSent),ages[0],ages[1],ages[2],ages[3],ages[4],ages[5],
                    (unsigned long)rx,long(lroundf(q*1000.f)),unsigned(finished),(unsigned long)cur,
                    ageI,long(lroundf(ma)),(unsigned long)r.wristSent,long(int32_t(r.wristPosition*51200.f)),tagH);
                return true;
            }
            Respond(reply,"J6LOG1 DCE1 %s %u %u %u %u %u %u %u RAM NO_READBACK",
                r.dceStatus,r.dceCount,armed,unsigned(r.dceIncomplete),
                unsigned(r.gains[0]),unsigned(r.gains[1]),unsigned(r.gains[2]),unsigned(r.gains[3]));
            return true;
        }
        Respond(reply,"error busy");
        return true;
    }
    if(wrist){
        // Passive snapshot. Never poll the bus or alter a motion/lease.
        uint32_t replies, age, currentAge;
        float measured,ma;
        bool done;
        {
            Critical section;
            const uint32_t t=HAL_GetTick();
            replies=r.wristReplies;
            age=replies?t-receivedTick[5]:UINT32_MAX;
            currentAge=(r.maSeen&64u)?t-r.maTick[5]:UINT32_MAX;
            measured=currentJoints.a[5]; ma=r.ma[5];
            done=motorJ[6]->state==CtrlStepMotor::FINISH;
        }
        Respond(reply,"J6D1 %u %lu %lu %ld %lu %ld %lu %u %lu %ld %ld",
            unsigned(isEnabled), (unsigned long)r.wristSent, (unsigned long)replies,
            long(lroundf(measured*100)),(unsigned long)age,long(lroundf(ma)),
            (unsigned long)currentAge,unsigned(done),(unsigned long)r.wristSentAt,
            long(lroundf(r.wristPosition*1000000)),long(lroundf(r.wristVelocity*1000000)));
        return true;
    }
    if(query || update) {
        ref_boot_info_t info{};
        if(!ref_boot_info(&info)){ Respond(reply,"REF1 ERR BOOT"); return true; }
        if(query) {
            char previous[16]{};
            formatVer(previous,info.previous);
            Respond(reply,"REF1 %c %s %s %s %u",info.slot?'B':'A',tag+9,previous,
                !RefReady || maintenance ? "checking":"idle",unsigned(info.reason));
        } else {
            // Motor power can be isolated: in that case no echo is expected.
            const uint32_t now=HAL_GetTick();
            bool recent=false;
            for(unsigned j=0;j<6;++j)
                if((receivedMask&(2u<<j)) && now-receivedTick[j]<500) recent=true;
            if(!RefReady || info.trial || isEnabled || RefMotionBlocked() ||
               nativeUsers || !commandHandler.Empty() || now-idleFrom<500 ||
               (recent && (!disableSent || !FeedbackFresh() || !r.stationary))){
                Respond(reply,"REF1 ERR BUSY");
            } else {
                maintenance=true; commandHandler.ClearFifo(); RefInvalidate();
                Respond(reply,"REF1 REBOOT");
                r.resetAt=HAL_GetTick();
            }
        }
        return true;
    }
    return false;
}
