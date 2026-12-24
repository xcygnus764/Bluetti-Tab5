#include <cstdio>
#include <cstdlib>
#include <vector>
#include "../main/oldconn.h"
int main(){ static OldConn o; o.clear(); int bad=0; auto CK=[&](bool b,int l){if(!b){bad++;printf("BAD %d\n",l);}};
 auto mk=[&](int sp,int fl,int data,uint32_t dst){ std::vector<uint8_t> f(54+data,7); for(int i=0;i<12;i++)f[i]=i; f[12]=8;f[13]=0; uint8_t*p=&f[14]; memset(p,0,40); p[0]=0x45; p[2]=(40+data)>>8;p[3]=40+data;p[8]=64;p[9]=6; OldConn::p32(p+12,0xC0A80502);OldConn::p32(p+16,dst); uint8_t*t=p+20; t[0]=sp>>8;t[1]=sp;t[2]=1;t[3]=0xBB; OldConn::p32(t+4,1000);OldConn::p32(t+8,5000);t[12]=0x50;t[13]=fl; return f;};
 uint8_t a[54]; uint32_t N=0xC0A805, X=0x08080808;
 auto f=mk(50000,0x18,10,X); CK(o.answer(f.data(),f.size(),N,a),__LINE__);
 CK(!memcmp(a,&f[6],6)&&!memcmp(a+6,&f[0],6),__LINE__); CK(OldConn::fold(OldConn::sum(a+14,20,0))==0,__LINE__); CK(OldConn::fold(OldConn::sum(a+34,20,OldConn::sum(a+26,8,26)))==0,__LINE__);
 CK(OldConn::g32(a+26)==X&&OldConn::g32(a+30)==0xC0A80502&&OldConn::g32(a+38)==5000&&a[47]==4&&a[36]==50000>>8&&a[34]==1,__LINE__);
 f=mk(50001,0,10,X); CK(o.answer(f.data(),f.size(),N,a)&&OldConn::g32(a+42)==1010&&a[47]==20,__LINE__);
 f=mk(50002,2,0,X); CK(!o.answer(f.data(),f.size(),N,a),__LINE__); f=mk(50002,0x10,0,X); CK(!o.answer(f.data(),f.size(),N,a),__LINE__);
 f=mk(50003,4,0,X); CK(!o.answer(f.data(),f.size(),N,a),__LINE__); f=mk(50004,0x10,0,0xC0A80501); CK(!o.answer(f.data(),f.size(),N,a),__LINE__);
 o.clear(); f=mk(50002,0x10,0,X); CK(o.answer(f.data(),f.size(),N,a),__LINE__);
 for(int i=0;i<3000000;i++){ int n=rand()%90; uint8_t*p=new uint8_t[n+1]; for(int k=0;k<n;k++)p[k]=rand(); if(n>24&&i%3){p[12]=8;p[13]=0;p[14]=0x45+(i%5==0);p[23]=6;p[16]=0;p[17]=rand()%90;p[20]=p[21]=0;} uint8_t*e=new uint8_t[n]; memcpy(e,p,n); o.answer(e,n,N,a); delete[]p; delete[]e; }
 puts(bad?"FAILED":"oldconn all OK"); }
