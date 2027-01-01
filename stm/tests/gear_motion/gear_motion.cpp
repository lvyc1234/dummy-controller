// Host test only. The existing USB/UART/CAN/RTOS fixture supplies no hardware.
#define main control_test_main
#include "../speed/control_test.cpp"
#undef main

namespace {
Six gears{};
float motorTurns(unsigned axis,float degrees) {
    return (degrees-zero[axis])*gears[axis]/360.f;
}
void position(const Six& q, bool wristDone=true) {
    for (unsigned i=0;i<6;++i) {
        CAN_RxHeaderTypeDef rx{};
        rx.StdId=((i+1)<<7)|0x23;
        rx.DLC=8;
        const float p=motorTurns(i,q[i]);
        uint8_t data[8]{};
        memcpy(data,&p,4);
        data[4]=i!=5 || wristDone;
        OnCanMessage(&ctx,&rx,data);
        CHECK(near(dummy.currentJoints.a[i],q[i]));
    }
}
void begin(const Six& signedReduction) {
    if(dummy.IsEnabled()) CHECK(send("!STOP")=="Stopped ok\r\n");
    gears=signedReduction;
    for (unsigned i=0;i<6;++i) {
        auto& motor=*dummy.motorJ[i+1];
        motor.inverseDirection=gears[i]<0;
        motor.reduction=uint8_t(std::abs(gears[i]));
    }
    position(home);
    CHECK(send("!START")=="Started ok\r\n");
    frames.clear();
    dummy.TransmitTarget();
    CHECK(frames.size()==6);
    for(unsigned i=0;i<6;++i) {
        CHECK(near(frames[i].position,motorTurns(i,home[i])));
        CHECK(near(frames[i].velocity,std::abs(gears[i])*(i==5?.005f:.002f)));
    }
    position(home);
}
void dispatch(const std::string& command,StreamSink& sink=usb) {
    CHECK(send(command,sink)=="15\r\n");
    process();
    frames.clear();
    dummy.TransmitTarget();
    CHECK(dummy.IsEnabled() && frames.size()==6);
}
void verify(const Six& q,const Six& rates) {
    for (unsigned i=0;i<6;++i) {
        const auto& f=frames[i];
        CHECK(f.id==(((i+1)<<7)|7));
        CHECK(near(f.position,motorTurns(i,q[i])));
        CHECK(f.velocity>0 && f.velocity<=10);
        CHECK(near(f.velocity,std::abs(gears[i])*rates[i]/360.f));
    }
}
void motion(const Six& g) {
    begin(g);
    const Six q{12,12,78,-12,-12,12};
    dispatch("J6[12,12,78,-12,-12,12,100,100,100,100,100,100]",uart);
    Six fast{};
    for (unsigned i=0;i<6;++i)
        fast[i]=std::min(3600.f/std::abs(g[i]),i==5?18.f:72.f);
    verify(q,fast);
    position(q);
    CHECK(!dummy.IsMoving());
    dispatch("&0,0,90,0,0,0,100");
    verify(home,{18,18,18,18,18,18});
    position(home);
    CHECK(!dummy.IsMoving());
    dispatch("J6[12,12,78,-12,-12,12,1,2,3,4,5,10]");
    verify(q,{.72f,1.44f,2.16f,2.88f,3.6f,7.2f});
    position(q);
    dispatch("&12,12,78,-12,-12,90,10",uart);
    CHECK(near(frames[5].position,g[5]/4.f));
    CHECK(near(frames[5].velocity,std::abs(g[5])*.02f));
    Six wrist=q;
    wrist[5]=90;
    position(wrist);
    CHECK(!dummy.IsMoving());
    CHECK(send("#GETJPOS").find("90.00\r\n")!=std::string::npos);
    CHECK(!dummy.MoveJ(0,0,90,0,0,180.01f));
    // The two public raw-motor interfaces retain the more restrictive
    // wrist limits. They cannot be used to request 30x direct-drive speed.
    auto& w=*dummy.motorJ[6];
    frames.clear();
    w.SetVelocitySetPoint(-100);
    CHECK(frames.size()==1 && near(frames.back().position,-.05f));
    w.SetVelocitySetPoint(NAN);
    w.SetPositionSetPoint(.51f);
    w.SetPositionWithVelocityLimit(.51f,10.f);
    CHECK(frames.size()==1);
    w.SetPositionWithVelocityLimit(.125f,10.f);
    CHECK(frames.size()==2 && near(frames.back().velocity,.05f));
    CHECK(w.SetAngleWithVelocityLimit(90,10.f));
    CHECK(near(frames.back().velocity,.05f*std::abs(g[5])));
    CHECK(near(frames.back().position,g[5]/4.f));
}
void budget(bool independentMove) {
    begin({100,-1,10,-30,50,-30});
    dispatch(independentMove?"J6[100,0,90,0,0,0,100,1,1,1,1,1]":"&100,0,90,0,0,0,100");
    CHECK(near(frames[0].velocity,10));
    // 100 degrees at 36 degrees/s. The old 72 degree/s deadline was 4778 ms.
    ticks+=7500;
    position(home);
    dummy.TransmitTarget();
    CHECK(dummy.IsEnabled() && dummy.IsMoving());
    ticks+=100;
    position(home);
    dummy.TransmitTarget();
    CHECK(!dummy.IsEnabled());
}
void cancelWrist(float wrist,bool split,bool stuck) {
    begin({50,-50,-50,-50,-50,wrist});
    dispatch("&0,0,90,0,0,1.8,10");
    ticks+=300;
    Six q=home;
    q[5]=.9f;
    position(q);
    CHECK(dummy.IsMoving());
    dispatch(split?"J6[0,0,90,0,0,0.9,1,1,1,1,1,2]":"&0,0,90,0,0,0.9,2");
    CHECK(near(frames.back().velocity,.004f*std::abs(wrist)));
    // First 0x07 position reply can carry the preceding FINISH even when
    // the angle equals the newly requested hold. It cannot end this move.
    position(q);
    CHECK(dummy.IsMoving());
    ticks+=5;
    dummy.TransmitTarget();
    CHECK(dummy.IsMoving());
    position(q,false);
    CHECK(dummy.IsMoving());
    ticks+=995;
    if(stuck) q[5]=1.35f;
    position(q,true);
    dummy.TransmitTarget();
    CHECK(dummy.IsEnabled() && dummy.IsMoving()==stuck);
    ticks+=1100;
    position(q,true);
    dummy.TransmitTarget();
    CHECK(dummy.IsEnabled()!=stuck);
}
}
int main() {
    try {
        dummy.Init();
        dummy.RefReady=true;
        motion({50,-50,-50,-50,-50,-1});
        motion({50,-50,-50,-50,-50,-30});
        motion({-100,1,30,100,-20,30});
        motion({1,-100,-1,-20,100,100});
        for(bool split:{false,true}) {
            budget(split);
            for(float wrist:{-1.f,-30.f,30.f,100.f}) {
                cancelWrist(wrist,split,false);
                cancelWrist(wrist,split,true);
            }
        }
        CHECK(irqDepth==0 && mutexDepth==0);
        std::cout<<"PASS gear conversion, signs, speed caps, deadlines, hold and stale FINISH. "
                 <<checks<<" checks\n";
        return 0;
    } catch(const std::exception& e) {
        std::cerr<<e.what()<<"\n";
        return 1;
    }
}
