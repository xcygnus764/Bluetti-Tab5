// g++ -std=c++17 -I main scripts/test_tether.cpp && ./a.out
#include <cstdio>
#include "tether_logic.h"
// A small world: networks in range, an iPhone near or not, a Shortcut that works or not.
struct World {
  bool home=false, homeWeak=false, hs=false, phone=false, shortcut=true, homeNear2=false;
  TetherLogic l; bool online=false, linked=false; int scan=0; int64_t scanAt=0, joinAt=-1; int join=0; int64_t hsAt=-1, advSince=-1;
  int links=0, signals=0; int64_t t=0; bool paused=false; bool noHome=false; bool quick=false,near1=false,bt=false,btW=false,way=false; int64_t advMs=0; int noBtS=0,hsTry=0;
  void sec(int n){ for(int k=0;k<n;k++){ t+=1000;
    if(hsAt>=0&&t>=hsAt){hs=true;hsAt=-1;}
    if(online&&((join==1&&!home)||(join==2&&!hs)))online=false;
    int s = (t<scanAt)?-1:scan;
    TetherIn i={t,true,paused,!noHome,online,linked,s,near1,false,quick,bt&&!btW,bt,bt?2000:quick?10000:60000}; if(way){i.noHs=bt||noBtS<45; noBtS=bt?0:noBtS+1; i.relook=bt?30000:10000;} btW=bt; if(l.st==TS_TRY_HS)hsTry++;
    TetherOut o=l.step(i);
    if(o.act==TA_LOOK_HOME){scan=home;scanAt=t+2000;join=0;}
    if(o.act==TA_LOOK_HS){scan=hs;scanAt=t+2000;join=0;}
    if(o.act==TA_JOIN_HOME)join=1; if(o.act==TA_JOIN_HS)join=2; if(o.act==TA_RELEASE&&!online)join=home?1:0;
    if(!online&&join==1&&home&&!homeWeak)online=true;
    if(!online&&join==2&&hs)online=true;
    if(o.drop&&linked)linked=false;
    if(o.adv)advMs+=1000;
    if(o.adv&&phone&&!linked){ if(advSince<0)advSince=t; if(t-advSince>=3000){linked=true;signals++;advSince=-1; if(shortcut&&hsAt<0&&!hs)hsAt=t+2000;} } else advSince=-1;
  } }
};
static int bad=0;
#define CK(c) do{ if(!(c)){printf("NG line %d: %s\n",__LINE__,#c);bad++;} }while(0)
int main(){
  { // on the phone's Wi-Fi with Bluetooth, home is found and being joined: Bluetooth becoming the way out must not break it off (2026-12-25)
    TetherLogic l; auto in=[](int64_t t,bool online,bool trying,bool now){ TetherIn i={t,true,false,true,online,false,0,true,trying,true,now,true,3000}; return i; };
    int64_t t=0; for(int k=0;k<20;k++){ t+=1000; l.step(in(t,true,false,false)); }
    for(int k=0;k<12;k++){ t+=1000; TetherOut o=l.step(in(t,false,true,k==0)); CK(o.act==TA_NONE); }
    t+=1000; l.step(in(t,true,false,false)); CK(l.st==TS_ONLINE);
    // without a join under way it does look for the phone at once
    TetherLogic m; t=0; m.step(in(t,true,false,false)); t+=1000; CK(m.step(in(t,false,false,true)).act==TA_LOOK_HS); }
  { World w; w.home=true; w.phone=true; w.join=1; w.sec(3600); CK(w.online&&w.signals==0&&w.advMs==0); }              // at home
  { World w; w.phone=true; w.sec(60); CK(w.online&&w.join==2&&w.signals==1); w.sec(60); CK(!w.linked&&w.signals==1); } // in the car
  { World w; w.phone=true; w.sec(60); w.hs=false; w.sec(90); CK(w.online&&w.signals==2); }                              // hotspot dropped
  { World w; w.hs=true; w.phone=true; w.sec(60); CK(w.online&&w.signals==0); }                                         // already on
  { World w; w.sec(7200); CK(!w.online&&w.signals==0&&w.advMs>6000000); w.phone=true; w.sec(90); CK(w.online&&w.signals==1);} // phone comes later
  { World w; w.phone=true; w.shortcut=false; w.sec(3600); CK(!w.online); printf("no shortcut: %d signals in 1 h\n",w.signals); CK(w.signals<=8&&w.signals>=4);}
  { World w; w.sec(120); w.home=true; w.sec(80); CK(w.online&&w.join==1&&w.signals==0); }                               // drives home
  { World w; w.home=true; w.homeWeak=true; w.phone=true; w.sec(180); CK(w.online&&w.join==2&&w.signals==1); }           // weak home
  { World w; w.home=true; w.join=1; w.phone=true; w.sec(30); w.home=false; w.sec(14); w.home=true; w.sec(10); CK(w.signals==0); w.sec(60); CK(w.online&&w.signals==0);} // router restart
  { World w; w.noHome=true; w.phone=true; w.sec(60); CK(w.online&&w.signals==1); }
  { World w; w.phone=true; w.paused=true; w.sec(600); CK(w.signals==0&&w.advMs==0); }
  { World w; w.quick=true; w.phone=false; w.sec(60); CK(!w.online); w.hs=true; w.sec(25); CK(w.online&&w.join==2); w.hs=false; w.sec(30); CK(!w.online); w.home=true; w.sec(25); CK(w.online&&w.join==1); } // hotspot mode
  { World w; w.hs=true; w.quick=true; w.join=2; w.sec(30); CK(w.online&&w.join==2); w.near1=true; w.online=false; w.join=0; w.sec(90); CK(!w.online); w.hs=false; w.home=true; w.sec(15); CK(w.online&&w.join==1); } // cut near home: not back to the hotspot
  { World w; w.hs=true; w.quick=true; w.join=2; w.sec(30); w.near1=true; w.online=false; w.join=0; w.sec(200); CK(w.online&&w.join==2); } // home never comes: the hotspot after all
  { World w; w.hs=true; w.quick=true; w.join=2; w.sec(30); w.online=false; w.join=0; w.sec(25); CK(w.online&&w.join==2); } // cut on the road: back at once
  { World w; w.quick=true; w.hs=true; w.sec(12); CK(w.online&&w.join==2); }  // away from home, hotspot there: joined within 12 s
  { World w; w.quick=true; w.home=true; w.sec(6); CK(w.online&&w.join==1); }
  { World w; w.quick=true; w.hs=true; w.sec(20); CK(w.online); w.near1=true; w.hs=false; w.sec(30); CK(!w.online); w.bt=true; w.hs=true; w.sec(6); CK(w.online&&w.join==2); }  // Bluetooth link up near home: the phone's Wi-Fi at once
  { World w; w.quick=true; w.sec(60); w.bt=true; w.sec(40); w.hs=true; w.sec(12); CK(w.online&&w.join==2); }  // its Wi-Fi comes a little later
  { World w; w.quick=true; w.bt=true; w.sec(60); w.home=true; w.sec(40); CK(w.online&&w.join==1); }  // home is still found
  { World w; w.quick=w.way=true; w.hs=true; w.sec(5); w.bt=true; w.sec(3600); CK(!w.online&&w.hsTry==0); w.home=true; w.sec(36); CK(w.online&&w.join==1); }  // the net goes over Bluetooth: never the phone's Wi-Fi, home within 36 s
  { World w; w.quick=w.way=true; w.home=true; w.join=1; w.sec(60); w.bt=true; w.sec(5); w.home=false; w.hs=true; w.sec(300); CK(!w.online&&w.hsTry==0); w.home=true; w.sec(36); CK(w.online&&w.join==1); }  // drives off and comes back
  { World w; w.quick=w.way=true; w.hs=true; w.sec(40); CK(!w.online); w.sec(30); CK(w.online&&w.join==2); }  // Bluetooth does not come up: the phone's Wi-Fi after all
  { World w; w.quick=w.way=true; w.noHome=true; w.hs=true; w.bt=true; w.sec(600); CK(!w.online&&w.hsTry==0); }
  { World w; w.quick=true; w.home=true; w.bt=true; w.sec(20); CK(w.online); w.home=false; w.hs=true; w.sec(20); CK(w.online&&w.join==2); w.hs=false; w.sec(30); CK(!w.online); w.home=true; w.sec(80); CK(w.online&&w.join==1); }  // hybrid: Wi-Fi moves as usual while Bluetooth stays up
  printf(bad?"%d NG\n":"all OK\n",bad); return bad; }
