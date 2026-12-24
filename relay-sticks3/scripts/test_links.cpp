#include <cstdio>
#include <cstdlib>
#include "../main/links.h"
static int bads=0;
#define CK(x) do{ if(!(x)){ bads++; printf("BAD line %d: %s\n",__LINE__,#x);} }while(0)
struct W { Links l; int64_t t=0; bool air[3]={0,0,0}, inet[3]={0,0,0}, wrong[3]={0,0,0}; int chn[3]={11,6,1}; int on=-1; int64_t scanEnd=0, joinEnd=0; int sk=0,sch=0; int jk=-1; int fulls=0, scansUp=0, switches=0; bool quiet=true; int clients=1;
 void act(Links::Act a){ if(a.d==Links::SCAN){ CK(!scanEnd&&!joinEnd); sk=a.k; sch=a.ch; scanEnd=t+(a.ch?120:1500); if(!a.ch){fulls++; CK(on<0);} if(on>=0)scansUp++; }
  else if(a.d==Links::JOIN||a.d==Links::LEAVE_JOIN){ if(a.d==Links::LEAVE_JOIN) CK(on>=0); on=-1; jk=a.k; joinEnd=t+900; switches++; } else if(a.d==Links::GIVE_UP){ joinEnd=0; on=-1; } }
 void run(int64_t ms){ for(int64_t e=t+ms;t<e;t+=20){
   if(on>=0&&!air[on]){ on=-1; if(!scanEnd) l.down(t); else { scanEnd=0; l.down(t);} }
   if(scanEnd&&t>=scanEnd){ scanEnd=0; bool f=air[sk]&&(!sch||sch==chn[sk]); act(l.scanned(t,f,chn[sk])); }
   if(joinEnd&&t>=joinEnd){ joinEnd=0; if(air[jk]&&!wrong[jk]){on=jk;l.joined(t);l.after_join(t);} else l.down(t); }
   act(l.step(t,on>=0&&inet[on],clients,quiet)); } } };
int main(){
 { W w; w.l.reset(1,-1,0); w.air[0]=w.inet[0]=1; w.run(5000); CK(w.on==0); w.run(600000); CK(w.scansUp==0&&w.switches==1);           // one network: never leaves it
   w.inet[0]=0; w.run(120000); CK(w.on==0&&w.scansUp==0); w.air[0]=0; w.run(60000); CK(w.on<0); w.air[0]=1; w.run(6000); CK(w.on==0); }
 { W w; w.l.reset(2,-1,0); w.l.ch[0]=11; w.l.ch[1]=6; w.air[0]=w.inet[0]=w.air[1]=w.inet[1]=1; w.run(5000); CK(w.on==0);
   w.air[0]=0; w.run(5000); CK(w.on==1); w.run(300000); CK(w.on==1); w.air[0]=1; w.run(65000); CK(w.on==0);                               // lost -> next -> back
   w.inet[0]=0; w.run(26000); CK(w.on==1); w.run(120000); CK(w.on==1); w.inet[0]=1; w.run(130000); CK(w.on==0);                            // no internet -> next, rests 3 min
   w.air[1]=0; w.inet[0]=0; w.run(300000); CK(w.on==0);                                                                                   // the other one is not there: stay
   w.inet[0]=1; w.air[1]=1; w.run(1000); w.inet[0]=w.inet[1]=0; int s=w.switches; w.run(600000); CK(w.switches-s<10); }                    // both dead: no wild jumping
 { W w; w.l.reset(2,-1,0); w.air[0]=w.air[1]=w.inet[0]=w.inet[1]=1; w.wrong[0]=1; w.run(12000); CK(w.on==1); int s=w.switches; w.run(600000); CK(w.on>=0||w.joinEnd); CK(w.switches-s<30); } // wrong password on the first
 { W w; w.l.reset(2,-1,0); w.air[0]=w.air[1]=w.inet[0]=w.inet[1]=1; w.l.ch[1]=6; w.run(8000); CK(w.on==0); w.act(w.l.go(w.t,1)); w.run(3000); CK(w.on==1); w.run(500000); CK(w.on==1); w.run(200000); CK(w.on==0); } // by hand
 { W w; w.l.reset(2,-1,0); w.l.ch[0]=11; w.l.ch[1]=6; w.air[1]=w.inet[1]=1; w.run(8000); CK(w.on==1); w.quiet=false; w.air[0]=w.inet[0]=1; w.run(300000); CK(w.on==1); w.run(500000); CK(w.on==0); } // busy: goes back later
 { W w; w.l.reset(3,-1,0); w.air[2]=w.inet[2]=1; w.run(15000); CK(w.on==2); w.l.reset(2,1,w.t); CK(w.l.cur==1); w.l.reset(0,-1,w.t); w.on=-1; w.run(5000); CK(w.on<0); }
 { W w; w.l.reset(2,-1,0); w.l.calm=true; w.chn[0]=9; w.l.ch[1]=6; w.run(400000); CK(w.fulls==0&&w.on<0); w.air[0]=w.inet[0]=1; w.run(200000); CK(w.on==0&&w.fulls==0); }  // calm: one channel per look, still found
 for(int two=0;two<2;two++){ W w; w.l.reset(1+two,-1,0); w.l.calm=true; w.l.ch[0]=11; w.air[0]=w.inet[0]=w.wrong[0]=1; w.run(1800000); CK(w.switches>=3&&w.switches<8); w.wrong[0]=0; w.run(600000); CK(w.on==0); }  // calm, wrong password: seldom
 for(int r=0;r<400;r++){ srand(r); W w; w.l.reset(1+rand()%3,-1,0); for(int k=0;k<60;k++){ for(int i=0;i<3;i++){ if(rand()%4==0)w.air[i]=!w.air[i]; if(rand()%4==0)w.inet[i]=!w.inet[i]; } w.quiet=rand()%2; w.clients=rand()%3; w.run(rand()%90000); if(!w.scanEnd&&!w.joinEnd&&rand()%8==0) w.act(w.l.go(w.t,rand()%4)); }
   for(int i=0;i<3;i++){w.air[i]=w.inet[i]=0;} w.air[w.l.n-1]=w.inet[w.l.n-1]=1; w.quiet=true; w.run(240000); CK(w.on==w.l.n-1); }
 puts(bads?"FAILED":"links all OK"); }
