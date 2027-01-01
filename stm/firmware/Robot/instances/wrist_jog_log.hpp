#pragma once
// One ordinary direct-drive wrist start per boot. Pure RAM observer.
// No allocations, no CAN calls, no actuator access, no lease updates.
// All writers and readers are serialized by motionMutex. The trigger
// in Publish is O(1), even with interrupts masked.
struct WristJogLog {
    struct Point {
        uint32_t at,tx,rx,ci;
        float goal,q,ma,turns,rps;
        uint16_t txAge;
        uint8_t posAge,maAge,flags,done;
    };
    static constexpr unsigned capacity=500,history=20;
    Point points[capacity]{};
    unsigned head{},count{},cursor[2]{};
    uint32_t origin{},last{};
    bool started{};
    const char *reason{};
    float start{},first{};
    const Point& at(unsigned i) const { return points[(head+i)%capacity]; }
    void finish(const char* why) {
        if(reason) return;
        if(started) reason=why;
        else head=count=0;
    }
    void trigger(uint32_t t,float q,float goal,bool solo){
        if(started || !solo || fabsf(goal-q)<.025f)return;
        if(count && (t-last>50 || t-at(0).at>250))head=count=0;
        started=true;origin=t;start=q;first=goal;
    }
    void sample(const Frame& f,bool enabled,float goal,uint32_t tx,uint32_t sentAt,
                float turns,float rps,uint32_t rx,uint32_t ci,bool done,
                uint32_t posAge,uint32_t maAge,unsigned flags) {
        if(reason)return;
        if(!enabled){ finish("MODE");return; }
        if(started && f.now-origin>5000u){finish("FULL");return;}
        if((count && f.now-last>50u) || (!count && started && f.now-origin>50u)){
            finish("GAP");if(reason)return;
        }
        if(!f.fresh || posAge>50u || maAge>50u || (count && f.now==last))return;
        if(!started && (count==history || (count && f.now-at(0).at>250u))) {
            head=(head+1)%capacity;--count;
        }
        const uint32_t txAge=f.now-sentAt;
        points[(head+count)%capacity]={f.now,tx,rx,ci,goal,f.q[5],f.ma[5],turns,rps,
            uint16_t(txAge>65535u?65535u:txAge),uint8_t(posAge),uint8_t(maAge),
            uint8_t(flags),uint8_t(done)};
        ++count;last=f.now;
        if(count==capacity)finish("FULL");
    }
    bool available() const {return reason && count && int32_t(last-origin)>=0;}
};
static_assert(sizeof(WristJogLog)<23000,"wrist log RAM budget");
