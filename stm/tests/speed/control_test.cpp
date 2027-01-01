#include "common_inc.h"
#include "ref_boot.h"
#include <array>
#include <limits>
#include <stdexcept>
#include <iostream>

using Six = std::array<float, 6>;
using Joint = DOF6Kinematic::Joint6D_t;
static unsigned checks;
#define CHECK(b) do { ++checks; if (!(b)) throw std::runtime_error(std::string("line ") + std::to_string(__LINE__) + ": " #b); } while (0)
static bool near(float a, float b) { return std::abs(a-b) < 0.0001f; }

// Cartesian kinematics and hardware are outside this joint-command test.
DOF6Kinematic::DOF6Kinematic(float,float,float,float,float,float) : armConfig{} {}
bool DOF6Kinematic::SolveFK(const Joint&, Pose6D_t&) { return false; }
bool DOF6Kinematic::SolveIK(const Pose6D_t&, const Joint&, IKSolves_t& out) {
    for (auto& q : out.config) for (auto& a : q.a) a = 9999.f;
    return false;
}
Joint operator-(const Joint& a, const Joint& b) {
    Joint q{};
    for (unsigned i=0;i<6;++i) q.a[i] = a.a[i]-b.a[i];
    return q;
}

static StreamSink usb{StreamSink::CHANNEL_TYPE_USB,{}}, uart{StreamSink::CHANNEL_TYPE_UART4,{}};
StreamSink *usbStreamOutputPtr=&usb, *uart4StreamOutputPtr=&uart;
static CAN_HandleTypeDef bus{CAN1};
static CAN_context ctx{&bus};
DummyRobot dummy(&bus);
static const Six home{0,0,90,0,0,0}, zero{0,-75,180,0,0,0}, ratio{50,-50,-50,-50,-50,-1};
static const Six dest{12,12,78,-12,-12,12}, settings{10,5,4,3,2,1};
static const std::string move="J6[12,12,78,-12,-12,12,10,5,4,3,2,1]";
struct Frame { unsigned id; float position, velocity; };
static std::vector<Frame> frames;
static int dropId = -1;
static int replyAxis=-1;
static int missingTx=-1;
static float probeAmps=0;
static bool losePostProbe=false;
static uint32_t txCounts[2048]{};
uint32_t CanDceTxCount(uint32_t id){return txCounts[id];}
bool CanDceWaitTx(uint32_t id,uint32_t before){
    CHECK(!irqDepth && mutexDepth);
    return txCounts[id]-before==1u;
}
static unsigned waited;
static std::string offsetCase;
static int32_t sampleOffset=-60;
static unsigned queries;
static void offsetReply(int32_t x,int id=6,unsigned dlc=8,unsigned ide=0,unsigned rtr=0){
    CAN_RxHeaderTypeDef h{};
    h.StdId=(id<<7)|0x24;h.DLC=dlc;h.IDE=ide;h.RTR=rtr;
    uint8_t bytes[8]{};
    memcpy(bytes,&x,4);
    OnCanMessage(&ctx,&h,bytes);
}
void CanWaitCurrent(const volatile uint32_t& seq, uint32_t before) {
    if(!frames.empty() && frames.back().id==0x324){
        CHECK(!irqDepth && mutexDepth && !dummy.IsEnabled() && !offsetCase.empty());
        offsetReply(2,4);offsetReply(3,6,8,4);offsetReply(4,6,8,0,2);
        CHECK(seq==before);
        if(offsetCase=="timeout" || (offsetCase=="lost" && queries<=3))return;
        if(offsetCase=="conflict" && queries==2)++sampleOffset;
        offsetReply(sampleOffset,6,offsetCase=="dlc"?4:8);
        if(offsetCase=="dup")offsetReply(sampleOffset);
        return;
    }
    CHECK(irqDepth==0 && !frames.empty() && (frames.back().id&127)==0x21);
    ++waited;
    if(replyAxis!=-1) {
        unsigned id=frames.back().id>>7;
        if(int(id)==replyAxis || (losePostProbe && frames.size()==7))return;
        dummy.RefCurrent(id,probeAmps);
        CHECK(seq!=before);
    }
}
CAN_context* get_can_ctx(CAN_HandleTypeDef*) { return &ctx; }
bool CanSendMessage(CAN_context*, uint8_t* d, CAN_TxHeaderTypeDef* h) {
    CHECK(irqDepth==0);
    if(h->StdId==0x324){
        CHECK(h->IDE==CAN_ID_STD && h->RTR==CAN_RTR_DATA && h->DLC==8);
        CHECK(mutexDepth && !dummy.IsEnabled() && !offsetCase.empty());
        for(int i=0;i<8;++i)CHECK(!d[i]);
        ++queries;
    }
    if (int(h->StdId)==dropId) return false;
    if(int(h->StdId)!=missingTx) ++txCounts[h->StdId];
    if(h->StdId>=0x317 && h->StdId<=0x31a){
        CHECK(mutexDepth && !dummy.IsEnabled());
        CHECK(h->IDE==CAN_ID_STD && h->RTR==CAN_RTR_DATA && h->DLC==8);
        const unsigned gains[]={200,80,3,2};
        CHECK(d[0]==gains[h->StdId-0x317]);
        for(unsigned i=1;i<8;++i) CHECK(d[i]==0);
    }
    float pos,vel;
    std::memcpy(&pos,d,4);
    std::memcpy(&vel,d+4,4);
    frames.push_back({h->StdId,pos,vel});
    return true;
}
static float turns(unsigned i,float deg) { return (deg-zero[i])*ratio[i]/360.f; }
static void report(unsigned i, float q, bool done=true, uint32_t dlc=8) {
    CAN_RxHeaderTypeDef h{};
    h.StdId=((i+1)<<7)|0x23;
    h.DLC=dlc;
    float p=turns(i,q);
    uint8_t bytes[8]{};
    memcpy(bytes,&p,4);
    bytes[4]=done;
    OnCanMessage(&ctx,&h,bytes);
}
static void feedback(const Six& q, bool done=true) {
    for (unsigned i=0;i<6;++i) report(i,q[i],done);
}
static void fragment(StreamSink& port, const std::string& str) {
    ASCII_protocol_parse_stream(reinterpret_cast<const uint8_t*>(str.data()),str.size(),port);
}
static std::string send(const std::string& s,StreamSink& port=usb) {
    port.text.clear();
    fragment(port,s+"\r\n");
    return port.text;
}
static void process() { dummy.commandHandler.ProcessNext(0); }
static void expectBatch(const Six& degrees, const Six& speed, float scale=1.f) {
    CHECK(frames.size()==6);
    for (unsigned i=0;i<6;++i) {
        const auto& f=frames[i];
        CHECK(f.id==(((i+1)<<7)|7));
        CHECK(near(f.position,turns(i,degrees[i])));
        CHECK(near(f.velocity,(i==5 ? (speed==Six{1,1,1,1,1,1} ? 0.005f : std::min(.05f,.002f*speed[i])) : 0.1f*speed[i])*scale));
    }
}
static void start() {
    feedback(home);
    CHECK(send("!START")=="Started ok\r\n");
    frames.clear();
}
static void noChange() {
    process();
    frames.clear(); dummy.TransmitTarget();
    expectBatch(dest, settings);
}

static void mainTests() {
    dummy.Init(); dummy.RefReady=true;
    frames.clear();
    CHECK(send("?J6")=="ok J6/1 v=1..100 modes=1,2,3\r\n");
    CHECK(send("?J6",uart)==usb.text);
    CHECK(send(move)=="error J6 rejected\r\n");
    CHECK(send("!START").find("error")==0);
    for (unsigned i=0;i<5;++i) report(i,home[i]);
    report(5,home[5],true,4);
    CHECK(send("!START").find("error")==0);
    report(5,NAN);
    CHECK(send("!START").find("error")==0);
    CHECK(frames.empty());
    start();
    // Two ports can interleave bytes without assembling one another's frames.
    usb.text.clear(); uart.text.clear();
    fragment(usb,move.substr(0,20));
    fragment(uart,"?J6\n");
    fragment(usb,move.substr(20)+"\r\n");
    CHECK(uart.text.find("ok J6/1")==0);
    CHECK(usb.text=="15\r\n");
    process();
    CHECK(usb.text=="15\r\nok J6 accepted\r\n");
    CHECK(uart.text.find("accepted")==std::string::npos);
    CHECK(frames.empty());
    dummy.TransmitTarget();
    expectBatch(dest,settings);
    std::cout<<"mode 2 motor speeds (rev/s):";
    for (const auto& f:frames) std::cout<<" "<<f.velocity;
    std::cout<<"\n";
    // A real frame from each axis is needed, and a previous FINISH alone is insufficient.
    feedback(home);
    CHECK(dummy.IsMoving());
    for (unsigned i=0;i<5;++i) report(i,dest[i]);
    CHECK(dummy.IsMoving());
    report(5,dest[5],false);
    CHECK(dummy.IsMoving());
    report(5,dest[5]);
    CHECK(!dummy.IsMoving());
    // Simulate each motor's capped travel from home. J1 and J2 both move 12 degrees.
    Six q=home;
    for (int step=1;step<=200;++step) {
        for (unsigned i=0;i<6;++i) {
            float amount=360.f*frames[i].velocity*0.01f/std::abs(ratio[i]);
            q[i]+=std::copysign(std::min(amount,std::abs(dest[i]-q[i])),dest[i]-q[i]);
        }
        if (step==100) CHECK(near(q[0],7.2f) && near(q[1],3.6f));
        if (step==200) CHECK(near(q[0],12.f) && near(q[1],7.2f));
    }
    std::cout<<"ideal travel at 1s: J1=7.2 J2=3.6, at 2s: J1=12 J2=7.2 degrees\n";
    for (std::string invalid : {"J6[0,0,90,0,0,0,1,1,1,1,1,0]", "J6[0,-74,90,0,0,0,1,1,1,1,1,1]",
            "J6[0,0,90,0,0,0,1,1,1,1,1,nan]", "J6[0,0,90,0,0,0,1,1,1,1,1,101]","J6[1,2,3]"}) {
        CHECK(send(invalid).find("error")==0);
        noChange();
    }
    CHECK(send(move+std::string("\0",1)+"123").find("error")==0);
    noChange();
    CHECK(send(std::string(257,'J')+move).find("error")==0);
    noChange();
    CHECK(send("&0,0,90,0,0,0,10,9,8,7,6,5")=="15\r\n");
    noChange();
    CHECK(usb.text.find("error motion")!=std::string::npos);
    J6Packet packet{};
    CHECK(j6_parse(move.c_str(),move.size(),&packet));
    packet.speed[0]=INFINITY;
    CHECK(!dummy.MoveJIndependent(packet));
    packet.speed[0]=1.f; packet.angle[5]=NAN;
    CHECK(!dummy.MoveJIndependent(packet));
    noChange();
    // A >64-byte wire command retains the final joint and speed.
    const std::string longMove="J6[-170.000,-73.000,180.000,-180.000,-100.000,180.000,100.000,90.000,50.500,10.250,5.125,1.001]";
    CHECK(longMove.size()>64);
    uart.text.clear();
    fragment(uart,longMove.substr(0,64));
    fragment(uart,longMove.substr(64)+"\n");
    CHECK(uart.text=="15\r\n");
    process();frames.clear();dummy.TransmitTarget();
    expectBatch({-170,-73,180,-180,-100,180},{100,90,50.5f,10.25f,5.125f,1.001f});
    // Uniform speed is saved and restored across a J6 move. Also check a zero-length target.
    feedback(home);
    CHECK(send("&12,6,90,0,0,0,8")=="15\r\n");
    process(); frames.clear(); dummy.TransmitTarget();
    expectBatch({12,6,90,0,0,0},{8,4,0,0,0,0});
    CHECK(send(move)=="15\r\n");
    noChange();
    CHECK(send(">12,6,90,0,0,0")=="15\r\n");
    process(); frames.clear(); dummy.TransmitTarget();
    expectBatch({12,6,90,0,0,0},{8,4,0,0,0,0});
    CHECK(dummy.MoveJ(0,0,90,0,0,0));
    frames.clear(); dummy.TransmitTarget();
    for (const auto& f:frames) CHECK(std::isfinite(f.velocity));
}

static void cancellationTests() {
    feedback(home);
    for (int i=15;i>=0;--i) CHECK(send(move)==std::to_string(i)+"\r\n");
    CHECK(send(move)=="error J6 rejected\r\n");
    CHECK(send("!STOP",uart)=="Stopped ok\r\n");
    CHECK(!dummy.IsEnabled());
    frames.clear();
    send("!STOP"); send("!HOME"); send("!RESET"); process(); dummy.TransmitTarget();
    CHECK(frames.empty());
    start();
    process(); dummy.TransmitTarget();
    expectBatch(home,{1,1,1,1,1,1});
    CHECK(send(move)=="15\r\n");
    afterPop=[] { send("!STOP",uart); start(); };
    process();afterPop={};
    dummy.TransmitTarget();
    expectBatch(home,{1,1,1,1,1,1});
    fragment(usb,move.substr(0,10));
    send("!STOP",uart); feedback(home); send("!START",uart);
    usb.text.clear();fragment(usb,move.substr(10)+"\n");
    CHECK(usb.text=="error J6 rejected\r\n");
    usb.text.clear();fragment(usb,move.substr(0,10));ticks+=501;
    feedback(home);fragment(usb,move.substr(10)+"\n");
    CHECK(usb.text=="error J6 expired\r\n");
    CHECK(send(move)=="15\r\n");
    CHECK(send("!DISABLE",uart)=="Disabled ok\r\n");
    frames.clear();send("!STOP");process();
    CHECK(frames.empty() && !dummy.IsEnabled());
    start();
    // Mode 4 is for tuning only.
    dummy.SetCommandMode(4); CHECK(send(move).find("error")==0);
    dummy.SetCommandMode(2);
    CHECK(send(move)=="15\r\n");process();
    ticks+=101;
    for(unsigned i=0;i<5;i++) report(i,home[i]);
    dummy.TransmitTarget();
    CHECK(!dummy.IsEnabled());
    CHECK(send("!START").find("error")==0);
    start();
    CHECK(send(move)=="15\r\n"); process();
    ticks+=60000; feedback(home,false);dummy.TransmitTarget();
    CHECK(!dummy.IsEnabled());
    start();
    CHECK(send(move)=="15\r\n"); process();dropId=(3<<7)|7;
    dummy.TransmitTarget();
    CHECK(!dummy.IsEnabled());
    CHECK(frames.back().id==((6<<7)|7) && near(frames.back().velocity,0.005f));
    start();
    CHECK(send("!STOP")=="error stop TX\r\n");
    CHECK(!dummy.IsEnabled());
    dropId=-1;
    start();
    CHECK(send(move)=="15\r\n");
    CHECK(send("#CMDMODE 1")=="ok Set command mode to [1]\r\n");
    CHECK(send("#CMDMODE 2",uart)=="Set command mode to [2]\r\n");
    process();frames.clear();dummy.TransmitTarget();
    expectBatch(home,{1,1,1,1,1,1});
    CHECK(send(move)=="15\r\n");
    process();
    CHECK(send("!DISABLE")=="Disabled ok\r\n");
    CHECK(frames.back().id==1);
    feedback(dest);
    CHECK(send("!START")=="Started ok\r\n");
    frames.clear();dummy.TransmitTarget();
    expectBatch(dest,{1,1,1,1,1,1});
    // A stationary axis can have a nonzero cap. No target is computed by
    // dividing the commanded angle by a time derived from another joint.
    feedback(home);frames.clear();
    CHECK(send("J6[0,0,90,0,0,0,10,5,4,3,2,1]")=="15\r\n");
    process();dummy.TransmitTarget();expectBatch(home,settings);
    feedback(home);dummy.TransmitTarget();ticks+=5000;feedback(home);
    dummy.TransmitTarget();CHECK(dummy.IsEnabled());
    ticks=UINT32_MAX-40;feedback(home);
    CHECK(send(move)=="15\r\n"); process(); ticks=30;
    dummy.TransmitTarget();CHECK(dummy.IsEnabled());
}

static void sequentialTests() {
    for (unsigned mode : {1u,3u}) {
        dummy.SetCommandMode(mode);
        feedback(home);frames.clear();
        CHECK(send(move,uart)=="15\r\n");
        int passes=0;
        delayed=[&] {
            ++passes; CHECK(passes<=3);
            if (passes==1) {
                expectBatch(dest,settings,mode==3 ? 0.3f : 1.f);
                feedback(home); // stale FINISH flags with incorrect angles
            }
            if (passes==2) for(unsigned i=0;i<5;i++) report(i,dest[i]);
            if (passes==3) report(5,dest[5]);
        };
        process();
        CHECK(passes==3 && uart.text=="15\r\nok J6 done\r\n");
        feedback(home);
        CHECK(send(move)=="15\r\n"); CHECK(send(move)=="14\r\n");
        delayed=[] { send("!STOP",uart); };
        process();
        CHECK(usb.text.find("error J6 cancelled")!=std::string::npos);
        CHECK(!dummy.IsEnabled());start();
        CHECK(send(move)=="15\r\n");
        delayed=[] { ticks+=101; dummy.TransmitTarget(); };
        process();
        CHECK(!dummy.IsEnabled()); start();
        CHECK(send(move)=="15\r\n");
        delayed=[] { feedback(dest); ticks+=101; }; // stale before done check
        process();
        CHECK(usb.text.find("error J6 cancelled")!=std::string::npos);
        CHECK(!dummy.IsEnabled()); start();
        CHECK(send(move)=="15\r\n");
        delayed=[] { send("!DISABLE",uart); };
        process();
        CHECK(usb.text.find("error J6 cancelled")!=std::string::npos);
        CHECK(!dummy.IsEnabled());start();
    }
    delayed={};
}

static void currents(const Six& ma) {
    for(unsigned i=0;i<6;++i) {
        CAN_RxHeaderTypeDef h{};
        h.StdId=((i+1)<<7)|0x21;
        h.DLC=8;
        const float a=ma[i]/1000.f;
        uint8_t b[8]{};
        std::memcpy(b,&a,4);
        OnCanMessage(&ctx,&h,b);
    }
}
static const Six rawBias{2,-215,128,-13,-42,6};
static void poll(int n=1) {
    while(n--) { ticks+=10;feedback(home);currents(rawBias);dummy.RefControlTick(); }
}
static void begins(const std::string& cmd,const std::string& match,StreamSink& link=usb){
    auto line=send(cmd,link);
    if(line.find(match)!=0) std::cerr<<cmd<<" -> "<<line<<"expected "<<match<<"\n";
    CHECK(line.find(match)==0);
}
static void integrationTests() {
    send("!DISABLE");
    dummy.SetCommandMode(2);
    CHECK(dummy.RefSelfTest());
    bootInfo.version=1000001; CHECK(!dummy.RefSelfTest()); bootInfo.version=1000000;
    CHECK(send("?REF",uart)=="REF1 A 1.0.0 - idle 0\r\n");
    dummy.RefReady=false;
    begins("?REF","REF1 A 1.0.0 - checking 0");
    begins("!START","error busy");
    dummy.RefReady=true;
    begins("!REF UPDATE ISOLATED","REF1 ERR BUSY");
    ticks+=120;
    begins("#GETJPOS","error stale");
    feedback(zero);
    begins("#GETJPOS","ok 0.00 -75.00 180.00");
    CHECK(send("!START")=="Started ok\r\n");
    CHECK(!dummy.MoveJ(0,-75,180,0,0,0));
    CHECK(dummy.MoveJ(0,-73,180,0,0,0));
    frames.clear();begins("!HOME","Started ok");CHECK(frames.size()==6);
    feedback(home);frames.clear();begins("!RESET","Started ok",uart);
    CHECK(near(frames[1].position,0) && near(frames[2].velocity,1));
    feedback(home);
    for(int m:{2,3}){
        dummy.SetCommandMode(m);dummy.SetJointSpeed(100);
        CHECK(dummy.MoveJ(0,0,90,0,0,120));
        frames.clear();dummy.TransmitTarget();
        CHECK(near(frames[5].velocity,m==2?.05f:.015f));
    }
    dummy.SetCommandMode(2);
    begins("!STOP","Stopped");start();dummy.TransmitTarget();
    begins("!REF UPDATE ISOLATED","REF1 ERR BUSY");
    delayed=[] {feedback(home);currents(rawBias);dummy.RefControlTick();};
    poll(70);

    const std::string before=send("?STATE",usb);
    const auto size=frames.size();
    for(auto* stream:{&uart,&usb}){
        for(auto cmd:{"#ZG FREE","#ZG HAND5","#ZG GUIDE5","#ZG LEARN","#ZG REFERENCE",
             "#ZG DIAG5","#ZG RETEST5","#ZG PING","#ZG STOP","?ZG","?ZGREST","?ZGJ3",
             "?J3G","^0,0,90,0,0,2","~0,0,90,0,0,3","=0,0,90,0,0,4"}){
            begins(cmd,"error",*stream);
            CHECK(dummy.IsEnabled() && dummy.commandHandler.Empty());
        }
    }
    CHECK(send("?STATE",uart)==before && size==frames.size());
    delayed={};
    dummy.RefBusError();poll();
    CHECK(!dummy.IsEnabled());
    begins("!START","error busy");
    begins("!DISABLE","Disabled ok");
    poll(70);
    bootInfo.trial=true;
    begins("!REF UPDATE ISOLATED","REF1 ERR BUSY");
    bootInfo.trial=false;
    begins("!REF UPDATE ISOLATED","REF1 REBOOT");
    begins("!START","error maintenance");
    CHECK(!rebootRequested);ticks+=249;dummy.RefControlTick();CHECK(!rebootRequested);
    ticks++;dummy.RefControlTick();CHECK(rebootRequested);
}
#include "instances/gear_wire.h"
#include <sstream>
static void telemetryTest(){
    dummy.Init();dummy.RefReady=true;
    unsigned last=0;
    auto probe=[&](bool enabled,bool fresh,int complete,int finish){
        const auto tx=frames.size();
        const auto s=send("?STATE",uart);
        CHECK(frames.size()==tx && s.size()<190 && s.substr(s.size()-2)=="\r\n");
        const auto crc=s.rfind(' ');
        CHECK(s.size()==crc+7 && gear_crc(s.data(),crc)==std::stoul(s.substr(crc+1,4),nullptr,16));
        std::istringstream input(s.substr(0,crc));
        std::string tag,q,ma;
        unsigned t,session,en,ok,ready,recent,arrival,missing,done;
        CHECK(input>>tag>>t>>session>>en>>ok>>ready>>recent>>arrival>>missing>>done>>q>>ma);
        CHECK(tag=="STATE1" && t==ticks && en==enabled && ok==fresh && ready==1);
        CHECK(recent<=1 && missing<=63 && done<=63 && arrival<=1);
        if(enabled){CHECK(session && (!last||session==last));last=session;}
        if(complete>=0)CHECK(int(arrival)==complete);
        if(finish>=0)CHECK(int(done)==finish);
        if(fresh)CHECK(q=="0,0,9000,0,0,0" && ma=="2,-215,128,-13,-42,6");
    };
    probe(false,false,0,-1);
    start();probe(true,false,0,-1);
    dummy.TransmitTarget();poll(5);
    probe(true,true,1,0);
    report(5,0,false);probe(true,true,0,32);
    report(5,0,true);probe(true,true,1,0);
    dummy.RefCurrent(3,NAN);probe(true,false,0,0);
    dummy.RefCurrent(3,11.f);probe(true,false,0,0);
    currents(rawBias);ticks+=50;probe(true,true,0,0);
    ++ticks;feedback(home);probe(true,false,0,0);
    currents(rawBias);ticks+=51;currents(rawBias);probe(true,false,0,0);
    const auto prev=last;
    begins("!DISABLE","Disabled ok");
    last=0;start();probe(true,false,0,-1);CHECK(prev+1==last);
    std::cout<<"PASS STATE1 CRC, status, session, FINISH, bad current, stale feedback, no CAN side effects\n";
}
static void calibrationTest(std::string scenario){
    dummy.Init();dummy.RefReady=true;
    // Raw reading while the mechanism is physically at L. It is unrelated to
    // the post-calibration coordinate system, by more than a full motor turn.
    const Six raw{7,10,85,0,0,5};
    auto loop=[&](Six q, int count) {
        for(int i=0;i<count;++i) {
            ticks+=10;feedback(q);currents(rawBias);dummy.RefControlTick();
        }
    };
    loop(raw,70);
    frames.clear();begins("!CALIBRATION","calibration started");loop(raw,50);
    CHECK(!dummy.CalibrationFault());
    CHECK(frames.size()>=6);
    for(unsigned i=0;i<6;++i){
        const auto& f=frames[frames.size()-6+i];
        CHECK((f.id&127)==7);
        CHECK(near(f.position,turns(i,raw[i]+zero[i]-home[i])));
    }
    for(auto& f:frames) CHECK((f.id&127)!=0x12 && (f.id&127)!=0x15);
    if(scenario=="interrupt"){
        begins("!STOP","Stopped ok");CHECK(dummy.CalibrationFault());
        begins("!START","error incomplete calibration");
        begins("!DISABLE","Disabled ok");CHECK(!dummy.RefNativeEnter());return;
    }
    if(scenario=="overload"){
        Six heavy=rawBias;heavy[1]=-501;
        ticks+=10;feedback(raw);currents(heavy);dummy.RefControlTick();
        CHECK(dummy.CalibrationFault());return;
    }
    Six final{};
    for(unsigned i=0;i<6;++i) final[i]=raw[i]+zero[i]-home[i];
    frames.clear();loop(final,65);
    unsigned offset=0;
    for(auto& f:frames) {CHECK((f.id&127)!=0x12);if(f.id==0x15) ++offset;}
    CHECK(offset==1);
    frames.clear();loop(final,75);
    CHECK(frames.size()==1 && frames[0].id==0x7f);
    dummy.RefBusError();loop(final,50);CHECK(resetTriggered);
}
static void studioTest(){
    dummy.Init();dummy.RefReady=true;
    const std::string raw="&0,0,90,0,0,2.50,\n";
    frames.clear();CHECK(dummy.RefSelfTest() && dummy.commandHandler.Empty() && frames.empty());
    frames.clear();
    fragment(usb,raw); process();
    CHECK(usb.text=="255\r\n" && frames.empty());
    start(); dummy.SetJointSpeed(2);
    usb.text.clear();
    fragment(usb,raw.substr(0,9));fragment(usb,raw.substr(9));process();
    std::cout<<"Studio USB 6 + trailing comma: "<<usb.text<<std::flush;
    CHECK(usb.text=="15\r\nok\r\n");
    dummy.TransmitTarget();
    CHECK(frames.size()==6 && frames.back().id==0x307);
    CHECK(near(frames.back().position,-2.5f/360) && near(frames.back().velocity,.004f));
    for(unsigned i=0;i<5;++i) CHECK(near(frames[i].position,turns(i,home[i])));
    for(auto s:{"&0,0,90,0,0,4,,","&0,0,90,0,0,4,5,","&0,0,90,0,0,,","&0,0,90,0,0,4,0",
                "&0,0,90,0,0,nan,","&0,0,90,0,0,181,","&0,-74,90,0,0,2,","&0,0,90,0,0,4,2.5x",
                ">0,0,90,0,0,2,","@0,0,90,0,0,2,"}){
        send(s);process();CHECK(usb.text.find("error motion")!=std::string::npos);
        CHECK(near(dummy.targetJoints.a[5],2.5f));
    }
    send("&0,0,90,0,0,1,",uart);process();
    CHECK(uart.text.find("error motion")!=std::string::npos);
    CHECK(near(dummy.targetJoints.a[5],2.5f));
    feedback(home);frames.clear();
    send("&0,0,90,0,0,-2.25,10",uart);process();dummy.TransmitTarget();
    CHECK(near(frames.back().position,2.25f/360) && near(frames.back().velocity,.020f));
    frames.clear();feedback(home);
    send("&0,0,90,0,0,-1.75,");process();dummy.TransmitTarget();
    CHECK(near(frames.back().position,1.75f/360) && near(frames.back().velocity,.020f));
    frames.clear();feedback(home);usb.text.clear();
    fragment(usb,"&0,0,90,0,0,1.25\n&0,0,90,0,0,2.75,\n");
    process();CHECK(near(dummy.targetJoints.a[5],1.25f));
    process();CHECK(near(dummy.targetJoints.a[5],2.75f));
    CHECK(dummy.commandHandler.Empty());
    usb.text.clear();fragment(usb,raw.substr(0,9));ticks+=501;feedback(home);
    fragment(usb,raw.substr(9));process();
    CHECK(usb.text=="error motion expired\r\n" && near(dummy.targetJoints.a[5],2.75f));
    ticks+=101;send("&0,0,90,0,0,3,");process();
    CHECK(usb.text.find("error motion")!=std::string::npos && near(dummy.targetJoints.a[5],2.75f));
    frames.clear();feedback(home);
    send("&0,0,90,0,0,2.50,");send("!STOP");process();
    CHECK(!dummy.IsEnabled() && frames.size()==6 && near(frames.back().position,0));
    std::cout<<"PASS Studio USB, split LF, signed J6, six/seven fields, rejection, stop and UART isolation\n";
}
static void dceTest(){
    dummy.Init();dummy.RefReady=true;
    auto off=[](){begins("!DISABLE","Disabled ok",uart);};
    auto pair=[&](){poll(70);off();poll(65);frames.clear();off();};
    auto status=[](const std::string& s){
        auto n=frames.size();begins("?J6LOG","J6LOG1 DCE1 "+s,uart);
        CHECK(n==frames.size() && !dummy.IsEnabled());
    };
    CHECK(frames.size()==6);
    for(auto& f:frames) CHECK((f.id&127)==0x14);
    frames.clear();
    poll(70);status("NONE 0 0 0");CHECK(frames.empty());
    start();off();poll(65);off();status("NONE 0 1 0");
    CHECK(frames.size()==2);
    poll(65);begins("!STOP","Stopped ok");off();CHECK(frames.size()==3);
    poll(65);begins("!DISABLE","Disabled ok",usb);CHECK(frames.size()==4);
    poll(65);off();poll(505);off();CHECK(frames.size()==6);
    poll(65);ticks+=101;off();CHECK(frames.size()==7);
    bootInfo.trial=true;pair();CHECK(frames.size()==1);bootInfo.trial=false;
    CHECK(dummy.RefNativeEnter());pair();CHECK(frames.size()==1);dummy.RefNativeLeave();
    missingTx=1;pair();CHECK(frames.size()==1);missingTx=-1;
    replyAxis=6;pair();CHECK(frames.size()==2);status("PROBE 0 0 0");
    replyAxis=0;probeAmps=-.019f;pair();status("PROBE 0 0 0");CHECK(frames.size()==2);
    probeAmps=0;
    for(int i=0;i<4;++i){
        missingTx=0x317+i;pair();
        status("INCOMPLETE "+std::to_string(i)+" 0 1");
        CHECK(frames.size()==unsigned(3+i));
        begins("!START","error");begins("!CALIBRATION","error");CHECK(!dummy.RefNativeEnter());
        missingTx=-1;dropId=0x317+i;pair();dropId=-1;
        status("INCOMPLETE "+std::to_string(i)+" 0 1");
        CHECK(frames.size()==unsigned(2+i));
    }
    losePostProbe=true;pair();status("POST_PROBE 4 0 1");
    begins("!START","error");CHECK(!dummy.IsEnabled());losePostProbe=false;
    pair();status("TX_OK 4 0 0 200 80 3 2 RAM NO_READBACK");
    CHECK(frames.size()==7 && frames[0].id==1 && frames[1].id==0x321 && frames.back().id==0x321);
    for(unsigned i=0;i<4;++i) CHECK(frames[i+2].id==0x317+i);
    poll(70);CHECK(frames.size()==7);begins("?J6DCE","J6LOG1 DCE1 TX_OK");
    CHECK(frames.size()==7);start();CHECK(dummy.IsEnabled());
    std::cout<<"PASS J6-only volatile DCE guards, byte packing, partial-write lock and recovery\n";
}
static void jogTest(std::string type){
    dummy.Init();dummy.RefReady=true;
    ticks=UINT32_MAX-782;
    start();dummy.TransmitTarget();
    // Presets, enable holds and multi-axis moves cannot claim the trace.
    CHECK(dummy.StartPreset(false));poll(10);
    dummy.SetJointSpeed(2);
    CHECK(dummy.MoveJ(.5f,0,90,0,0,.4f));dummy.TransmitTarget();poll(3);
    CHECK(dummy.MoveJ(0,0,90,0,0,0));dummy.TransmitTarget();poll(25);
    begins("!DISABLE","Disabled ok");
    CHECK(send("?J6LOG",uart).find(" X1 ")!=std::string::npos);
    start();dummy.TransmitTarget();
    poll(35);
    const auto origin=ticks;
    CHECK(origin>UINT32_MAX-100);
    bool byAxis=type=="STOP";
    if(byAxis){
        CHECK(send("J6[0,0,90,0,0,0.14,2,2,2,2,2,2]",uart)=="15\r\n");
        process();
    } else {
        CHECK(send("&0,0,90,0,0,0.14,2",uart)=="15\r\n");
        process();
    }
    Six q=home,ma=rawBias;
    int n=type=="FULL"?490:12;
    for(int t=1;t<=n;++t){
        if(t==6)CHECK(dummy.MoveJ(0,0,90,0,0,.20f));
        frames.clear();dummy.TransmitTarget();
        CHECK(frames.size()==6 && frames.back().id==0x307 &&
              near(frames.back().position,-(t<6?.14f:.20f)/360.f));
        q[5]=std::min(.20f,.01f*t);ma[5]=-t;
        ticks+=10;feedback(q,t>=20);currents(ma);dummy.RefControlTick();
        CHECK(frames.size()==9 && (frames.back().id&127)==0x21);
        CHECK(send("?J6LOG",uart).find(" W2 ")==std::string::npos && frames.size()==9);
    }
    if(type=="STOP"){
        CHECK(dummy.commandHandler.EmergencyStop());
        CHECK(send("?J6LOG",uart).find(" W2 ")==std::string::npos);
    }
    if(type=="GAP"){ticks+=60;feedback(q);currents(ma);dummy.RefControlTick();}
    if(type=="MODE"){dummy.SetCommandMode(4);ticks+=10;feedback(q);currents(ma);dummy.RefControlTick();}
    begins("!DISABLE","Disabled ok");
    ticks+=5100;feedback(q);dummy.RefControlTick();
    frames.clear();
    auto first=send("?J6LOG",usb);
    CHECK(first.find(" W2 ")!=std::string::npos && send("?J6DCE").find(" W2 ")==std::string::npos);
    n=std::min(500,20+n);
    for(int i=0;i<n;++i){
        auto s=send("?J6LOG",uart);
        CHECK(s.size()<=224 && s.find("J6LOG1 DCE1 NONE 0 0 0 200 80 3 2 RAM NO_READBACK W2 ")==0);
        if(!i)CHECK(first==s);
        int idx,total,startQ,goal,ms,plan,pos,maV,ageP,ageI,wire,vel,done,ageTx,flags;
        unsigned clock,tx,rx,ci;
        char cause[12]={};
        CHECK(sscanf(s.c_str()+s.find(" W2 ")+4,"%u%d%d%11s%d%d%d%d%d%d%d%d%u%d%d%u%u%d%d%d",
             &clock,&idx,&total,cause,&startQ,&goal,&ms,&plan,&pos,&maV,&ageP,&ageI,
             &tx,&wire,&vel,&rx,&ci,&done,&ageTx,&flags)==20);
        const int t=i-19;
        CHECK(clock==origin && idx==i && total==n && type==cause && startQ==0 && goal==140);
        CHECK(ms==t*10 && !ageP && !ageI && rx && ci && tx);
        if(t>0){
            CHECK(plan==(t<6?140:200) && pos==std::min(t*10,200) && maV==-t);
            CHECK(wire==(t<6?-19:-28) && vel==4000 && done==(t>=20) && ageTx==10);
            CHECK(flags==(byAxis && t<6));
        } else CHECK(plan==0 && pos==0 && maV==6 && flags==2);
        CHECK(frames.empty() && !dummy.IsEnabled());
        if(type=="DISABLE")std::cout<<"JOGPAGE "<<s;
    }
    CHECK(send("?J6LOG",uart)==first && frames.empty());
    start();CHECK(send("?J6LOG",uart).find(" W2 ")==std::string::npos);
    CHECK(dummy.MoveJ(0,0,90,0,0,-.18f));dummy.TransmitTarget();poll(3);
    begins("!DISABLE","Disabled ok");
    CHECK(send("?J6LOG",uart).find(" "+type+" 0 140 ")!=std::string::npos);
    CHECK(mutexDepth==0 && irqDepth==0);
    std::cout<<"PASS first ordinary wrist trace "<<type<<" "<<n<<" pages, disabled only, no extra CAN\n";
}
static void wristTest(){
    dummy.Init();dummy.RefReady=true;
    Six q={-2.08f,0,90.01f,0,0,-.10f};
    feedback(q);
    CHECK(send("!START")=="Started ok\r\n");
    frames.clear();
    fragment(usb,"&-2.08,0,90.01,0,0,");
    ASCII_reset_usb_line();
    begins("3.50,2","error unsupported");
    process();CHECK(frames.empty());
    CHECK(send("&-2.08,0,90.01,0,0,3.50,2")=="15\r\n");
    process();dummy.TransmitTarget();
    CHECK(frames.size()==6 && frames.back().id==0x307);
    CHECK(near(frames.back().position,-3.5f/360) && near(frames.back().velocity,.004f));
    CHECK(int(frames.back().velocity*51200)>=204);
    const auto s=send("?J6DIAG");
    CHECK(s.find("J6D1 1 1 1 -10 ")==0 && s.find(" -9722 4000\r\n")!=std::string::npos);
    CHECK(frames.size()==6 && dummy.IsMoving());
    q[5]=3.5f;feedback(q);
    CHECK(!dummy.IsMoving());
    CHECK(send("?J6DIAG").find("J6D1 1 1 2 350 ")==0);
    CHECK(frames.size()==6);
    std::cout<<"PASS USB fragment reset, direct J6 target, velocity, feedback and passive diagnostic\n";
}
static void offsetTest(const std::string &type){
    offsetCase=type;
    if(type=="zero")sampleOffset=0;
    if(type=="positive")sampleOffset=51140;
    if(type=="min")sampleOffset=INT32_MIN;
    dummy.Init();dummy.RefReady=true;
    if(type=="wrap")ticks=UINT32_MAX-736u;
    frames.clear();
    auto query=[](StreamSink& s)->std::string{
        auto r=send("?J6LOG",s);
        CHECK(r.size()<=224 && r.find("J6LOG1 DCE1 NONE 0 0 0 200 80 3 2 RAM NO_READBACK X1 ")==0);
        auto tag=r.find(" H1 ");
        return tag==std::string::npos?"":r.substr(tag+4);
    };
    auto observe=[](int n){while(n--){ticks+=10;feedback(home);dummy.RefControlTick();}};
    CHECK(query(uart).empty());observe(20);CHECK(query(usb).empty());
    observe(45);
    ticks+=110;
    CHECK(query(uart).empty());dummy.RefControlTick();
    observe(70);CHECK(queries==0 && frames.empty());
    if(type=="native"){
        CHECK(dummy.RefNativeEnter());dummy.RefNativeLeave();CHECK(query(usb).empty() && !queries);
    }else if(type=="enabled"){
        begins("!START","Started ok");
        begins("?J6LOG","error busy");
        begins("!STOP","Stopped ok");observe(80);
        CHECK(!queries && query(usb).empty());
    }else{
        if(type=="dropped")dropId=0x324;
        std::string value;
        for(int i=0;i<9;++i){
            offsetReply(1024);
            value=query(i%2?usb:uart);
            CHECK(!value.empty());
            const auto prev=queries;
            CHECK(query(uart)==value && queries==prev);
            observe(14);
            CHECK(query(usb)==value && queries==prev);
            observe(2);
            CHECK(!dummy.IsEnabled() && !dummy.DisableSent() && !dummy.RefMotionBlocked());
            for(auto f:frames)CHECK(f.id==0x324);
        }
        if(type=="dup" || type=="dlc")CHECK(queries==1 && value=="1 0 ERR\r\n");
        else if(type=="conflict")CHECK(queries==2 && value=="2 1 ERR\r\n");
        else if(type=="timeout" || type=="dropped")CHECK(queries==6 && value=="6 0 TIMEOUT\r\n");
        else {
            CHECK(queries==(type=="lost"?6u:3u));
            CHECK(value==std::to_string(queries)+" 3 "+std::to_string(sampleOffset)+"\r\n");
        }
        CHECK(send("#GETJPOS").find("ok 0.00 0.00 90.00 0.00 0.00 0.00")==0);
    }
    CHECK(mutexDepth==0 && irqDepth==0);
    std::cout<<"PASS H1 "<<type<<" reads="<<queries<<"\n";
}
int main(int argc, char** argv) {
    try {
        if(argc==3 && std::string(argv[1])=="offset"){offsetTest(argv[2]);return 0;}
        if(argc==3 && std::string(argv[1])=="jog"){jogTest(argv[2]);return 0;}
        if(argc>1 && std::string(argv[1])=="dce"){dceTest();return 0;}
        if(argc>1 && std::string(argv[1])=="telemetry"){telemetryTest();return 0;}
        if(argc>1 && std::string(argv[1])=="wrist"){wristTest();return 0;}
        if(argc>1 && std::string(argv[1])=="studio"){studioTest();return 0;}
        if(argc>1){ calibrationTest(argv[1]);std::cout<<"PASS calibration "<<argv[1]<<"\n";return 0; }
        mainTests();cancellationTests();sequentialTests();integrationTests();
        CHECK(mutexDepth==0 && irqDepth==0);
        std::cout<<"PASS: "<<checks<<" checks (firmware host harness, no hardware)\n";
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<"\n";
        return 1;
    }
    return 0;
}
