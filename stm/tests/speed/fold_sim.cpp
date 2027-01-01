// Offline host regression. This file has no serial or network facilities.
#define main control_test_main
#include "control_test.cpp"
#undef main
#include <iostream>
#include <iomanip>
int main(int argc, char** argv) {
  if (argc!=2) return 2;
  const int code=std::stoi(argv[1]);
  CHECK(code==8193 || code==8194);
  Six measured={3.17f,-75,179.99f,-.14f,-4.46f,360.f*code/51200.f};
  const Six initial=measured;
  Six target=initial,rate{},peak{};
  const Six goal={0,0,90,0,0,57.61f};
  ticks=1000; bootInfo={0,TEST_REF_CODE,TEST_REF_CODE-1,0,false};
  dummy.Init();dummy.RefReady=true;feedback(measured);
  int batches=0;
  unsigned finish=0;
  auto sample=[&](){
    for(int j=0;j<6;++j) report(j,measured[j],fabsf(measured[j]-target[j])<.0001f);
    if (ticks%10==0) {currents(rawBias);dummy.RefControlTick();}
    frames.clear();dummy.TransmitTarget();
    unsigned mask=0;
    for(const auto& f:frames){
      if((f.id&127)!=7)continue;
      const unsigned j=(f.id>>7)-1;
      CHECK(j<6 && std::isfinite(f.position) && std::isfinite(f.velocity));
      CHECK(!(mask&(1<<j)));mask|=1<<j;
      const auto pos=int(f.position*51200.f);
      target[j]=zero[j]+360.f*pos/51200.f/ratio[j];
      rate[j]=fabsf(360.f*f.velocity/ratio[j]);
      if(j==5)CHECK(std::abs(pos+code)<=1);
      if(ticks>=2500&&ticks<68000){
        CHECK(rate[j]<=1.441f);
        CHECK(fabsf(target[j]-goal[j])<(j==5?.01f:.001f));
        peak[j]=std::max(peak[j],rate[j]);
      }
    }
    CHECK(mask==63 && dummy.IsEnabled()); ++batches;
  };
  delayed=[&] { if(ticks%5==0)sample(); };
  begins("!START","Started ok",uart);
  for(;ticks<2500;++ticks) if(ticks%5==0)sample();
  begins("&0,0,90,0,0,57.61,2","15",uart);
  process();
  CHECK(uart.text.find("ok")!=std::string::npos);
  for(;ticks<70000;ticks+=5){
    sample();
    bool done=true;
    for(int j=0;j<6;++j){
      // Ideal velocity hold, recalculated from commanded rate and origin to
      // exclude iterative float error. Driver effort and friction are not modeled.
      const float limit=static_cast<float>((ticks+5-2500)*.001)*rate[j];
      const float delta=target[j]-initial[j];
      measured[j]=initial[j]+std::max(-limit,std::min(limit,delta));
      CHECK(measured[j]<=std::max(initial[j],goal[j])+.01f &&
            measured[j]>=std::min(initial[j],goal[j])-.01f);
      if(fabsf(measured[j]-goal[j])>.01f)done=false;
    }
    if(done&&!finish)finish=ticks+5-2500;
  }
  CHECK(finish>62000&&finish<63000);
  std::cout<<"raw "<<code<<" simulated_arrival_ms "<<finish<<" batches "<<batches<<" speeds ";
  for(float v:peak)std::cout<<v<<" ";
  std::cout<<"J6_degrees "<<initial[5]<<" to "<<target[5]<<"\n";
  const auto pending=frames.size();
  const auto reply=send("?STATE",uart);
  CHECK(frames.size()==pending);
  CHECK(reply.rfind("STATE1 70000 1 1 1 1 1 1 0 0 ",0)==0);
  begins("!DISABLE","Disabled ok",uart);
  CHECK(!dummy.IsEnabled());
  return 0;
}
