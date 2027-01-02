#include "Render/ShadowClipFastProbe.hpp"
#include <cassert>
#include <random>
#include <iostream>
using namespace CppProject::ShadowClipProbe;
static std::array<float,4> mul(const float* m,const std::array<float,4>& p,bool fma,bool reverse)
{
 std::array<float,4> out{};
 for(int r=0;r<4;++r)for(int j=0;j<4;++j){int c=reverse?3-j:j;out[r]=fma?std::fma(m[c*4+r],p[c],out[r]):out[r]+m[c*4+r]*p[c];}
 return out;
}
static std::array<float,4> combined(const float* q,const float* v,const std::array<float,4>& w,bool fma,bool reverse)
{
 float m[16]={};
 for(int c=0;c<4;++c)for(int r=0;r<4;++r)for(int j=0;j<4;++j)
 {
  int k=reverse?3-j:j;
  m[c*4+r]=fma?std::fma(q[k*4+r],v[c*4+k],m[c*4+r]):m[c*4+r]+q[k*4+r]*v[c*4+k];
 }
 return mul(m,w,fma,reverse);
}
static unsigned xy(const std::array<float,4>& p){return (p[0]>p[3]?1:0)|(p[0]<-p[3]?2:0)|(p[1]>p[3]?4:0)|(p[1]<-p[3]?8:0);}
static unsigned face(const std::array<float,4>& world,const float* v,int f,bool d3d,bool fused)
{
 float x=world[0]-v[0],y=world[1]-v[1],z=world[2]-v[2],a=0,b=0,c=0;
 auto dot=[&](float a,float b,float c,float d){return fused?std::fma(a,b,c*d):a*b+c*d;};
 switch(f){case 0:a=y;b=z;c=x;break;case 1:a=-y;b=z;c=-x;break;case 2:a=-x;b=z;c=y;break;case 3:a=x;b=z;c=-y;break;case 4:a=x*v[8];b=dot(y,v[9],z,v[10]);c=dot(y,v[11],z,v[3]);break;case 5:a=x*v[8];b=dot(y,-v[9],z,v[10]);c=dot(y,v[11],z,-v[3]);break;}
 std::array<float,4> p={a*v[4],b*v[5],fused?std::fma(c,v[6],v[7]):c*v[6]+v[7],c};
 return xy(p)|(p[2]>p[3]?16:0)|(p[2]<(d3d?0:-p[3])?32:0);
}
int main()
{
 float I[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
 Box edge={Range{1,1},Range{0,0},Range{0,0},Range{1,1}};
 assert(!SingleView(edge,I,I,I));
 FastPass pass;assert(pass.Single(I,I));assert(!FastReject(edge,I,pass));
 Box far={Range{10000,10001},Range{0,1},Range{0,1},Range{1,1}};
 assert(SingleView(far,I,I,I));assert(FastReject(far,I,pass));
 float P[12]={0,0,0,1,1,1,1.002f,-1,1,1,.0001f,-.0001f};
 assert(PointMultiview(far,I,P,false));assert(PointMultiview(far,I,P,true));
 assert(pass.Point(P,false));assert(FastReject(far,I,pass));assert(pass.Point(P,true));assert(FastReject(far,I,pass));
 // Exact signed face inequality can hold although independent clip-z/w intervals overlap.
 float light[12]={0,60,110,1,1,-1,600.0f/599.0f,-600.0f/599.0f,1,1,.0001f,-.0001f};
 float translated[16];std::copy(I,I+16,translated);translated[12]=10000;translated[14]=8;
 Box cube={Range{-8,8},Range{-8,8},Range{-8,8},Range{1,1}};
 unsigned slowMask[6]={},fastMask[6]={};double oldFar[6]={},fastFar[6]={};
 assert(!PointMultiview(cube,translated,light,true,slowMask,oldFar));
 assert(pass.Point(light,true)&&FastReject(cube,translated,pass,fastMask,fastFar));
 assert(slowMask[0]==0&&(fastMask[0]&16)&&oldFar[0]<=0&&fastFar[0]>0);
 float bad[16];std::copy(I,I+16,bad);bad[0]=std::numeric_limits<float>::infinity();assert(!SingleView(far,bad,I,I));assert(!FastReject(far,bad,pass));
 std::mt19937 rng(270102);std::uniform_real_distribution<float> v(-3,3),p(-10000,10000),s(0,50);
 size_t single=0,multi=0,fastSingle=0,fastMulti=0,overlapSingle=0,overlapMulti=0;
 FastPass singlePass,pointPass;
 for(int i=0;i<100000;++i)
 {
  float M[16],V[16],Q[16];for(int j=0;j<16;++j){M[j]=v(rng);V[j]=v(rng);Q[j]=v(rng);}
  Box box{};for(int j=0;j<3;++j){float a=p(rng),b=a+s(rng);box[j]={a,b};}box[3]={1,1};
  float params[12];std::copy(P,P+12,params);for(int j=0;j<3;++j)params[j]=p(rng);params[4]=0.5f+std::abs(v(rng));params[5]=0.5f+std::abs(v(rng));
  bool one=SingleView(box,M,V,Q),many=PointMultiview(box,M,params,i%2);single+=one;multi+=many;
  assert(singlePass.Single(V,Q)&&pointPass.Point(params,i%2));
  const bool fastOne=FastReject(box,M,singlePass),fastMany=FastReject(box,M,pointPass);
  fastSingle+=fastOne;fastMulti+=fastMany;overlapSingle+=one&&fastOne;overlapMulti+=many&&fastMany;
  one|=fastOne;many|=fastMany;
  if(!one&&!many)continue;
  unsigned all=15,faces[6]={63,63,63,63,63,63};
  for(int corner=0;corner<8;++corner)for(int op=0;op<4;++op)
  {
   std::array<float,4> x{};for(int j=0;j<3;++j)x[j]=float((corner>>j)&1?box[j].hi:box[j].lo);x[3]=1;
   auto w=mul(M,x,op&1,op&2);w[3]=1;
   if(one){all&=xy(mul(Q,mul(V,w,op&1,op&2),op&1,op&2));all&=xy(combined(Q,V,w,op&1,op&2));}
   if(many)for(int f=0;f<6;++f)faces[f]&=face(w,params,f,i%2,op&1);
  }
  if(one)assert(all);if(many)for(auto f:faces)assert(f);
 }
 assert(single>1000&&multi>1000&&fastSingle>1000&&fastMulti>1000);std::cout<<"slow/fast/overlap single "<<single<<" "<<fastSingle<<" "<<overlapSingle<<"; point "<<multi<<" "<<fastMulti<<" "<<overlapMulti<<"\n";
}
