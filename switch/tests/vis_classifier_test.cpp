// Standalone host test: c++ -std=c++17 -I wiicompiled/runtime/include switch/tests/vis_classifier_test.cpp -o /tmp/vis_test
#include "vis_classifier.h"
#include <cstdio>
#include <limits>
static int fails=0;
static void ck(const char*n,bool c){ if(!c){std::printf("FAIL %s\n",n);++fails;} }
int main(){
 float I[12]={1,0,0,0, 0,1,0,0, 0,0,1,0};
 float O[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
 auto C=[&](float a,float b,float c,float d,float e,float f,bool p=false,const float*pr=nullptr,const float*mo=nullptr){
   float mn[3]={a,b,c},mx[3]={d,e,f}; return VisCensus::Classify(mn,mx,mo?mo:I,I,pr?pr:O,p); };
 ck("inside",C(-.5f,-.5f,-1,.5f,.5f,1).cls==0);
 ck("left",C(-3,-.5f,-1,-2,.5f,1).cls==1);
 ck("right",C(2,-.5f,-1,3,.5f,1).cls==1);
 ck("above",C(-.5f,2,-1,.5f,3,1).cls==1);
 ck("below",C(-.5f,-3,-1,.5f,-2,1).cls==1);
 ck("straddleL",C(-2,-.5f,-1,0,.5f,1).cls==0);
 ck("straddleR",C(0,-.5f,-1,2,.5f,1).cls==0);
 ck("straddleT",C(-.5f,0,-1,.5f,2,1).cls==0);
 ck("straddleB",C(-.5f,-2,-1,.5f,0,1).cls==0);
 ck("enclosing",C(-5,-5,-1,5,5,1).cls==0);
 ck("margin-borderline",C(1.05f,-.5f,-1,2,.5f,1).cls==2);
 auto m=C(1.2f,-.5f,-1,2,.5f,1); ck("m01-not-m03",m.cls==1&&m.m01&&!m.m03);
 ck("m03",C(1.4f,-.5f,-1,2,.5f,1).m03);
 ck("edge-not-strict",C(1.0f,-.5f,-1,2,.5f,1).cls==0);
 ck("inverted",C(1,0,0,-1,1,1).cls==-1);
 ck("nan",C(std::numeric_limits<float>::quiet_NaN(),0,0,1,1,1).cls==-1);
 ck("zero-vol-classifiable",C(2,-.5f,0,3,.5f,0).cls==1);
 float P[16]={1,0,0,0, 0,1,0,0, 0,0,-1,-2, 0,0,-1,0}; // GX-like perspective, w=-z
 ck("persp-inside",C(-1,-1,-6,1,1,-4,true,P).cls==0);
 ck("persp-behind",C(-1,-1,1,1,1,3,true,P).behind);
 auto x=C(-1,-1,-2,1,1,2,true,P); ck("mixed-w",x.cls==2&&x.mixedW);
 ck("persp-offaxis",C(20,-1,-6,30,1,-4,true,P).cls==1);
 float R[12]={0,-1,0,3, 1,0,0,0, 0,0,1,0}; // rotate 90 + translate x=3
 ck("rotated",C(-.5f,-.5f,-1,.5f,.5f,1,false,nullptr,R).cls==1);
 float T[12]={1,0,0,0, 0,1,0,0, 0,0,1,-10};
 ck("cam-like",C(-2,-1,-1,2,1,1,true,P,T).cls==0);
 std::printf(fails?"VIS-TEST FAIL %d\n":"VIS-TEST PASS\n",fails); return fails?1:0;
}
