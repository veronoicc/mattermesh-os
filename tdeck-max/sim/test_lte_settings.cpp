#include <cassert>
#include <iostream>
#include "services/lte_settings.h"
using namespace device;
static bool same(const LteSettings &a,const LteSettings &b){return a.modem==b.modem&&a.network==b.network&&a.roaming==b.roaming&&a.pin==b.pin&&a.apn==b.apn&&a.apnUser==b.apnUser&&a.apnPass==b.apnPass&&a.rat==b.rat&&a.dns1==b.dns1&&a.dns2==b.dns2&&a.clockSync==b.clockSync&&a.psm==b.psm&&a.psmTauS==b.psmTauS&&a.psmActiveS==b.psmActiveS&&a.edrx==b.edrx&&a.edrxCode==b.edrxCode;}
// Starts from a non-default struct so a reset-to-default on failure is caught.
static bool bad(const char *k,const char *v,const char *why){LteSettings s;s.modem=true;s.network=NetMode::CellOnly;s.roaming=true;s.pin="1234";s.apn="a";s.apnUser="u";s.apnPass="p";s.rat=RatMode::GsmOnly;s.dns1="1.1.1.1";s.dns2="8.8.8.8";s.clockSync=false;s.psm=true;s.psmTauS=7;s.psmActiveS=8;s.edrx=true;s.edrxCode=9;
 LteSettings before=s;std::string w;bool ok=lteSetField(s,k,v,w);return !ok&&w==why&&same(s,before);}
int main(){
 {LteSettings s;assert(!s.modem&&s.network==NetMode::WifiThenCell&&!s.roaming&&s.rat==RatMode::Auto&&s.dns1.empty()&&s.dns2.empty()&&s.clockSync&&!s.psm&&s.psmTauS==3600&&s.psmActiveS==60&&!s.edrx&&s.edrxCode==5);}
 assert(ratCnmp(RatMode::Auto)==2&&ratCnmp(RatMode::LteOnly)==38&&ratCnmp(RatMode::GsmOnly)==13);
 for(int i=0;i<RatModeCount;i++){LteSettings s;std::string w;assert(lteSetField(s,"rat",ratModeName(RatMode(i)),w)&&int(s.rat)==i);}
 assert(validIpv4("1.1.1.1")&&validIpv4("0.0.0.0")&&validIpv4("255.255.255.255"));
 for(const char *b:{"256.1.1.1","1.1.1","1.1.1.1.1","a.b.c.d","","01.2.3.4","1..1.1","+1.1.1.1","1.1.1.1."})assert(!validIpv4(b));
 assert(validSimPin("")&&validSimPin("1234")&&!validSimPin("123")&&!validSimPin("123456789")&&!validSimPin("12a4"));
 // valid values, one per row
 {LteSettings s;std::string w;
  assert(lteSetField(s,"modem","1",w)&&s.modem);assert(lteSetField(s,"modem","off",w)&&!s.modem);assert(lteSetField(s,"modem","on",w)&&s.modem);
  assert(lteSetField(s,"roaming","1",w)&&s.roaming);assert(lteSetField(s,"clock","0",w)&&!s.clockSync);assert(lteSetField(s,"psm","1",w)&&s.psm);assert(lteSetField(s,"edrx","1",w)&&s.edrx);
  assert(lteSetField(s,"network","wifi",w)&&s.network==NetMode::WifiOnly);assert(lteSetField(s,"network","wifi-cell",w)&&s.network==NetMode::WifiThenCell);assert(lteSetField(s,"network","cell",w)&&s.network==NetMode::CellOnly);
  assert(lteSetField(s,"pin","1234",w)&&s.pin=="1234");assert(lteSetField(s,"pin","",w)&&s.pin.empty());
  assert(lteSetField(s,"apn","internet",w)&&s.apn=="internet");assert(lteSetField(s,"apn","",w)&&s.apn.empty());
  assert(lteSetField(s,"apnuser","u",w)&&s.apnUser=="u");assert(lteSetField(s,"apnpass","p",w)&&s.apnPass=="p");assert(lteSetField(s,"apn",std::string(63,'a'),w));
  assert(lteSetField(s,"dns1","1.1.1.1",w)&&s.dns1=="1.1.1.1");assert(lteSetField(s,"dns2","8.8.8.8",w)&&s.dns2=="8.8.8.8");assert(lteSetField(s,"dns1","",w)&&s.dns1.empty());
  assert(lteSetField(s,"tau","35712000",w)&&s.psmTauS==35712000);assert(lteSetField(s,"tau","0",w)&&s.psmTauS==0);
  assert(lteSetField(s,"active","11160",w)&&s.psmActiveS==11160);assert(lteSetField(s,"edrxv","15",w)&&s.edrxCode==15);assert(lteSetField(s,"edrxv","0",w)&&s.edrxCode==0);}
 // invalid values: exact text, struct unchanged
 for(const char *k:{"modem","roaming","clock","psm","edrx"}){assert(bad(k,"2",(std::string(k)+": 0 or 1").c_str()));}
 assert(bad("network","lan","network: wifi, wifi-cell or cell"));
 assert(bad("pin","12","pin: 4-8 digits")&&bad("pin","12ab","pin: 4-8 digits"));
 assert(bad("apn","a\"b","apn: up to 63 characters, no quotes")&&bad("apn",std::string(64,'a').c_str(),"apn: up to 63 characters, no quotes"));
 assert(bad("apnuser","a\"b","apnuser: up to 63 characters, no quotes")&&bad("apnpass","a\"b","apnpass: up to 63 characters, no quotes"));
 assert(bad("rat","5g","rat: auto, lte or gsm"));
 assert(bad("dns1","1.1.1","dns1: dotted IPv4")&&bad("dns2","x","dns2: dotted IPv4"));
 assert(bad("tau","35712001","tau: 0-35712000 s")&&bad("tau","","tau: 0-35712000 s")&&bad("tau","-1","tau: 0-35712000 s")&&bad("tau","1x","tau: 0-35712000 s")&&bad("tau","99999999999","tau: 0-35712000 s"));
 assert(bad("active","11161","active: 0-11160 s"));
 assert(bad("edrxv","16","edrxv: 0-15"));
 assert(bad("bogus","1","unknown key"));
 std::cout<<"PASS: LteSettings defaults, validators and lte set grammar\n";}
