// Standalone host test: c++ -std=c++17 -I wiicompiled/runtime/include switch/tests/mapcull2d_test.cpp -o /tmp/mc_test
#include "mapcull2d.h"
#include <cstdio>
#include <initializer_list>
#include <limits>
static int fails=0;
static void ck(const char*n,bool c){ if(!c){std::printf("FAIL %s\n",n);++fails;} }
int main(){
 using namespace MapCull2d;
 Pre ok; ok.obj=ok.joint=ok.cam=ok.entry=true; ok.camId=5; ok.projType=1; ok.in3d=0;
 ok.parts=2; ok.flag0=0x00100280u; ok.flag4=0x30;
 ck("eligible",Precheck(ok)==-1);
 ck("flag2-eligible",Precheck([&]{Pre p=ok;p.flag0|=2;return p;}())==-1);
 auto P=[&](auto f){Pre p=ok;f(p);return Precheck(p);};
 ck("null-obj",P([](Pre&p){p.obj=false;})==kBad);
 ck("null-entry",P([](Pre&p){p.entry=false;})==kBad);
 ck("cam11",P([](Pre&p){p.camId=11;})==kNot2d);
 ck("persp",P([](Pre&p){p.projType=0;})==kNot2d);
 ck("in3d",P([](Pre&p){p.in3d=1;})==kNot2d);
 ck("flip-both",P([](Pre&p){p.projType=0;p.in3d=1;})==kNot2d);
 ck("offid",P([](Pre&p){p.offscreenId=3;})==kOffscreenId);
 ck("scissor",P([](Pre&p){p.scissorId=1;})==kScissor);
 ck("parts0",P([](Pre&p){p.parts=0;})==kBad);
 ck("parts9",P([](Pre&p){p.parts=9;})==kBad);
 ck("state140",P([](Pre&p){p.state140=1;})==kState140);
 ck("state140-nondl-first",P([](Pre&p){p.state140=1;p.flag0&=~0x80u;})==kState140);
 ck("nondl",P([](Pre&p){p.flag0&=~0x80u;})==kFlags);
 for(uint32_t b:{0x1u,0x10u,0x20u,0x400u,0x800u,0x4000u})
   ck("flag0-keep",P([&](Pre&p){p.flag0|=b;})==kFlags);
 ck("flag4-hide",P([](Pre&p){p.flag4|=0x4000;})==kFlags);
 ck("flag4-sys",P([](Pre&p){p.flag4|=0x200000;})==kFlags);
 ck("baddl",P([](Pre&p){p.dlValid=false;})==kBad);
 float I[12]={1,0,0,0, 0,1,0,0, 0,0,1,0};
 float O[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
 auto F=[&](float a,float b,float c,float d,float e,float f,const float*mo=nullptr){
   float mn[3]={a,b,c},mx[3]={d,e,f}; return Final(mn,mx,mo?mo:I,I,O); };
 ck("cull-right",F(2,-.5f,-1,3,.5f,1).reason==kCulled);
 ck("cull-planar",F(2,-.5f,0,3,.5f,0).reason==kCulled && F(2,-.5f,0,3,.5f,0).planar);
 ck("cull-above",F(-.5f,2,-1,.5f,3,1).reason==kCulled);
 ck("margin-0101",F(1.101f,-.5f,-1,2,.5f,1).reason==kCulled);
 ck("margin-exact-01-kept",F(1.1f,-.5f,-1,2,.5f,1).reason!=kCulled);
 ck("borderline",F(1.05f,-.5f,-1,2,.5f,1).reason==kBorderline);
 ck("edge",F(1.0f,-.5f,-1,2,.5f,1).reason==kOnscreen);
 ck("inside",F(-.5f,-.5f,-1,.5f,.5f,1).reason==kOnscreen);
 ck("enclosing",F(-5,-5,-1,5,5,1).reason==kOnscreen);
 ck("straddle",F(0,-.5f,-1,3,.5f,1).reason==kOnscreen);
 ck("point",F(2,0,0,2,0,0).reason==kBad);
 ck("inverted",F(3,0,0,2,1,1).reason==kBad);
 ck("nan",F(std::numeric_limits<float>::quiet_NaN(),0,0,1,1,1).reason==kBad);
 ck("inf",F(2,0,0,std::numeric_limits<float>::infinity(),1,1).reason==kBad);
 float T[12]={1,0,0,10, 0,1,0,0, 0,0,1,0};
 ck("moved-off",F(-.5f,-.5f,-1,.5f,.5f,1,T).reason==kCulled);
 float T2[12]={1,0,0,-10, 0,1,0,0, 0,0,1,0};
 ck("moved-back",F(9.5f,-.5f,-1,10.5f,.5f,1,T2).reason==kOnscreen);
 float S[12]={4,0,0,0, 0,1,0,0, 0,0,1,0};
 ck("scaled-straddle",F(0,-.5f,-1,1,.5f,1,S).reason==kOnscreen);
 std::printf(fails?"MAPCULL2D-TEST FAIL %d\n":"MAPCULL2D-TEST PASS\n",fails); return fails?1:0;
}
