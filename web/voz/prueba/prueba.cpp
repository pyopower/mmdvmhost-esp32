#include "../Vocoder.h"
#include "../c2/codec2.h"
#include "../ysf/YSFDefines.h"
#include "../ysf/YSFFICH.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
extern "C" { uint8_t* v_in(); int16_t* v_pcm(); int v_err(); void v_reset(); int v_decode(int,int); }
static FILE* tramas=fopen("tramas.bin","wb");static int dec(int k,int l){uint8_t h[2]={uint8_t(k),uint8_t(l)};fwrite(h,1,2,tramas);fwrite(v_in(),1,l,tramas);int n=v_decode(k,l);return n;}
static const uint8_t rW[36]={0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,2,0,2,0,2,0,2,0,2,0,2,0,2},rX[36]={23,10,22,9,21,8,20,7,19,6,18,5,17,4,16,3,15,2,14,1,13,0,12,10,11,9,10,8,9,7,8,6,7,5,6,4},rY[36]={0,2,0,2,0,2,0,2,0,3,0,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3},rZ[36]={5,3,4,2,3,1,2,0,1,13,0,12,22,11,21,10,20,9,19,8,18,7,17,6,16,5,15,4,14,3,13,2,12,1,11,0};
static std::vector<double> env(const std::vector<int16_t>& x){std::vector<double> e;for(size_t i=0;i+160<=x.size();i+=160){double s=0;for(int k=0;k<160;k++)s+=double(x[i+k])*x[i+k];e.push_back(log10(s/160+100));}return e;}
static double corr(const std::vector<int16_t>&a,const std::vector<int16_t>&b){auto A=env(a),B=env(b);double best=-1;for(int lag=0;lag<6;lag++){double ma=0,mb=0,sab=0,sa=0,sb=0;int n=0;for(size_t i=0;i+lag<B.size()&&i<A.size();i++){ma+=A[i];mb+=B[i+lag];n++;}ma/=n;mb/=n;for(int i=0;i<n;i++){double p=A[i]-ma,q=B[i+lag]-mb;sab+=p*q;sa+=p*p;sb+=q*q;}best=fmax(best,sab/sqrt(sa*sb+1e-9));}return best;}
static void set(uint8_t*p,unsigned i,int b){if(b)p[i>>3]|=0x80>>(i&7);else p[i>>3]&=~(0x80>>(i&7));}
int main(int c,char**v){FILE*f=fopen(v[1],"rb");fseek(f,44,0);std::vector<int16_t>x(8000*12);x.resize(fread(x.data(),2,x.size(),f));x.resize(x.size()/4800*4800);fclose(f);printf("muestras %zu\n",x.size());bool bien=true;
 auto rep=[&](const char*n,std::vector<int16_t>&y){double r=corr(x,y);printf("%-10s muestras %zu parecido %.3f\n",n,y.size(),r);bien&=r>0.8&&y.size()==x.size();char o[64];snprintf(o,64,"%s.raw",n);FILE*g=fopen(o,"wb");fwrite(y.data(),2,y.size(),g);fclose(g);};
 {CCodec2 e(true);v_reset();std::vector<int16_t>y;for(size_t i=0;i<x.size();i+=320){uint8_t*p=v_in();p[0]=0;p[1]=5;e.codec2_encode(p+2,&x[i]);e.codec2_encode(p+10,&x[i+160]);int n=dec(1,18);y.insert(y.end(),v_pcm(),v_pcm()+n);}rep("m17",y);}
 {CAMBE2 e;v_reset();std::vector<int16_t>y;int fn=0;for(size_t i=0;i<x.size();i+=800){uint8_t t[120]={};CYSFFICH h;uint8_t z[6]={};h.load(z);h.setFI(YSF_FI_COMMUNICATIONS);h.setDT(YSF_DT_VD_MODE2);h.setFN(fn);h.setFT(6);fn=(fn+1)%7;h.encode(t);for(int k=0;k<5;k++){char d[49];e.encode(&x[i+160*k],d);VD2::writeVCH(t+30,k,d);}memcpy(v_in(),t,120);int n=dec(2,120);y.insert(y.end(),v_pcm(),v_pcm()+n);}rep("ysf",y);}
 {CAMBE2 e;v_reset();std::vector<int16_t>y;int er=0;for(size_t i=0;i+480<=x.size();i+=480){uint8_t t[33]={};for(int k=0;k<3;k++){char d[49],fr[4][24]={};e.encode(&x[i+160*k],d);mbe_encodeAmbe3600x2450Frame(d,fr);for(int j=0;j<36;j++){unsigned o=k*72+2*j;if(o>=108)o+=48;set(t,o,fr[rW[j]][rX[j]]);set(t,o+1,fr[rY[j]][rZ[j]]);}}memcpy(v_in(),t,33);int n=dec(3,33);er+=v_err();y.insert(y.end(),v_pcm(),v_pcm()+n);}printf("errores dmr %d\n",er);rep("dmr",y);}
 // silencio DMR conocido: tres veces B9E881526173002A6B
 {v_reset();const uint8_t s[9]={0xB9,0xE8,0x81,0x52,0x61,0x73,0x00,0x2A,0x6B};uint8_t b[27],t[33]={};for(int k=0;k<3;k++)memcpy(b+9*k,s,9);for(unsigned i=0;i<216;i++)set(t,i<108?i:i+48,b[i>>3]>>(7-(i&7))&1);memcpy(v_in(),t,33);int n=dec(3,33);int m=0;for(int i=0;i<n;i++)m=std::max(m,abs(v_pcm()[i]));printf("silencio dmr: errores %d pico %d\n",v_err(),m);bien&=v_err()==0&&m<200;}
 puts(bien?"BIEN":"MAL");return !bien;}
