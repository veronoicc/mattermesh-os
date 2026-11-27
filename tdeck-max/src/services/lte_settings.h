#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string>
// LTE modem and network settings (Settings > Cellular rows up to Roaming, plus RAT, DNS, network time, PSM/eDRX), kept in NVS
// namespace "mmlte" by services/modem.cpp. Pure (no Arduino) so the page logic, the engine and the host tests share it.
namespace device {
// Which link the data uses (weather, map tiles, MQTT): see services/net_route.h.
enum class NetMode:uint8_t {WifiOnly=0,WifiThenCell=1,CellOnly=2};
constexpr int NetModeCount=3;
inline const char *netModeName(NetMode m){return m==NetMode::WifiOnly?"Wi-Fi only":m==NetMode::CellOnly?"Cellular only":"Wi-Fi, then cellular";}
// Radio access technology preference (AT+CNMP).
enum class RatMode:uint8_t {Auto=0,LteOnly=1,GsmOnly=2};
constexpr int RatModeCount=3;
inline const char *ratModeName(RatMode m){return m==RatMode::LteOnly?"lte":m==RatMode::GsmOnly?"gsm":"auto";}
inline int ratCnmp(RatMode m){return m==RatMode::LteOnly?38:m==RatMode::GsmOnly?13:2;}
constexpr size_t LtePinMax=8,LteTextMax=63;
constexpr uint32_t LtePsmTauMax=35712000,LtePsmActiveMax=11160;
struct LteSettings {
 bool modem=false;// modem powered and started
 NetMode network=NetMode::WifiThenCell;
 bool roaming=false;// data allowed while roaming
 std::string pin,apn,apnUser,apnPass;
 RatMode rat=RatMode::Auto;
 std::string dns1,dns2;// empty: use the network's DNS
 bool clockSync=true;// network time (NITZ) sets the clock when nothing better exists
 bool psm=false;uint32_t psmTauS=3600,psmActiveS=60;// power saving mode: periodic TAU and active time, seconds
 bool edrx=false;uint8_t edrxCode=5;// extended DRX cycle, 4-bit code of AT+CEDRXS
};
inline bool validSimPin(const std::string &s){if(s.empty())return true;if(s.size()<4||s.size()>LtePinMax)return false;for(char c:s)if(c<'0'||c>'9')return false;return true;}
inline bool validIpv4(const std::string &s){int octets=0;size_t i=0;
 while(true){size_t st=i;uint32_t v=0;while(i<s.size()&&s[i]>='0'&&s[i]<='9'){v=v*10+uint32_t(s[i]-'0');if(i-st>=3)return false;i++;}
  if(i==st||v>255||(i-st>1&&s[st]=='0'))return false;octets++;
  if(i==s.size())return octets==4;if(s[i]!='.'||octets==4)return false;i++;}}
// The serial `lte set <key> <value>` grammar. On failure s is unchanged and why says what is accepted.
inline bool lteSetField(LteSettings &s,const std::string &key,const std::string &value,std::string &why){
 auto flag=[&](bool &f){if(value=="1"||value=="on")f=true;else if(value=="0"||value=="off")f=false;else{why=key+": 0 or 1";return false;}return true;};
 auto text=[&](std::string &f){if(value.size()>LteTextMax||value.find('"')!=std::string::npos){why=key+": up to 63 characters, no quotes";return false;}f=value;return true;};
 auto ip=[&](std::string &f){if(!value.empty()&&!validIpv4(value)){why=key+": dotted IPv4";return false;}f=value;return true;};
 auto num=[&](uint32_t max,uint32_t &out){if(value.empty()||value.size()>8)return false;uint32_t v=0;for(char c:value){if(c<'0'||c>'9')return false;v=v*10+uint32_t(c-'0');}if(v>max)return false;out=v;return true;};
 uint32_t n=0;
 if(key=="modem")return flag(s.modem);if(key=="roaming")return flag(s.roaming);if(key=="clock")return flag(s.clockSync);if(key=="psm")return flag(s.psm);if(key=="edrx")return flag(s.edrx);
 if(key=="network"){if(value=="wifi")s.network=NetMode::WifiOnly;else if(value=="wifi-cell")s.network=NetMode::WifiThenCell;else if(value=="cell")s.network=NetMode::CellOnly;else{why="network: wifi, wifi-cell or cell";return false;}return true;}
 if(key=="pin"){if(!validSimPin(value)){why="pin: 4-8 digits";return false;}s.pin=value;return true;}
 if(key=="apn")return text(s.apn);if(key=="apnuser")return text(s.apnUser);if(key=="apnpass")return text(s.apnPass);
 if(key=="rat"){if(value=="auto")s.rat=RatMode::Auto;else if(value=="lte")s.rat=RatMode::LteOnly;else if(value=="gsm")s.rat=RatMode::GsmOnly;else{why="rat: auto, lte or gsm";return false;}return true;}
 if(key=="dns1")return ip(s.dns1);if(key=="dns2")return ip(s.dns2);
 if(key=="tau"){if(!num(LtePsmTauMax,n)){why="tau: 0-35712000 s";return false;}s.psmTauS=n;return true;}
 if(key=="active"){if(!num(LtePsmActiveMax,n)){why="active: 0-11160 s";return false;}s.psmActiveS=n;return true;}
 if(key=="edrxv"){if(!num(15,n)){why="edrxv: 0-15";return false;}s.edrxCode=uint8_t(n);return true;}
 why="unknown key";return false;}
const LteSettings &lteSettings();// current values (NVS-backed, loaded at modemBegin)
LteSettings lteSettingsCopy();// the same values, safe from any task
bool lteApply(const LteSettings &next);// stores them in NVS, restarts what changed; false if NVS refused
}
