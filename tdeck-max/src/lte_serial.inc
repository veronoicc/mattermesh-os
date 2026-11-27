// Serial test commands for the LTE data API and the CoAP client ("lte ..." and "coap ..."); there is no UI for them. Included by main.cpp after cellular_app.inc.
// Immediate commands run on the main loop; anything that blocks (DNS, ping, UDP, CoAP) runs on one "lte-cli" worker task at a time.
#include <atomic>
#include <functional>
#include "services/coap_client.h"
#include "services/lte.h"
#include "services/lte_settings.h"
#include "services/modem.h"
static std::atomic<bool> lteCliBusy(false);
static device::CoapSecurity lteCliPsk;static bool lteCliHasPsk=false;// RAM only, never persisted
static std::string lteTok(std::string s){if(s.empty())return "-";for(auto &c:s)if(c==' ')c='_';return s;}
static std::string lteEsc(const std::string &d,size_t cap){std::string o;char b[8];for(size_t i=0;i<d.size()&&i<cap;i++){unsigned char c=(unsigned char)d[i];if(c=='\\')o+="\\\\";else if(c>=0x20&&c<=0x7E)o+=char(c);else{snprintf(b,sizeof b,"\\x%02X",c);o+=b;}}return o;}
static std::string lteWord(std::string &rest){size_t a=rest.find_first_not_of(' ');if(a==std::string::npos){rest.clear();return "";}size_t e=rest.find(' ',a);std::string w=rest.substr(a,e==std::string::npos?std::string::npos:e-a);rest=e==std::string::npos?std::string():rest.substr(e+1);size_t b=rest.find_first_not_of(' ');rest=b==std::string::npos?std::string():rest.substr(b);return w;}
static void lteCliRun(std::function<void()> fn){
 if(lteCliBusy.exchange(true)){Serial.println("LTE_BUSY");return;}
 auto *job=new std::function<void()>(std::move(fn));
 if(xTaskCreatePinnedToCore([](void *p){auto *j=(std::function<void()>*)p;(*j)();delete j;lteCliBusy=false;vTaskDelete(nullptr);},"lte-cli",16384,job,1,nullptr,1)!=pdPASS){delete job;lteCliBusy=false;Serial.println("LTE_BUSY");}}
static const char *ltePhaseName(device::ModemPhase p){static const char *n[]={"off","powering","starting","nosim","pin","puk","searching","registered","denied","failed"};return n[int(p)];}
static void lteStatusPrint(){
 auto m=device::modemStatus();auto &c=m.cell;static const char *dn[]={"idle","connecting","online","failed"};
 Serial.printf("LTE_STATUS phase=%s data=%s model=%s op=%s rat=%d ip=%s csq=%d imei=%s iccid=%s imsi=%s fw=%s sys=%s mccmnc=%s band=%s earfcn=%d pci=%d cell=%ld tac=%d rsrp=%d rsrq10=%d rssi=%d snr=%d udp=%s rat_ok=%d psm=%d edrx=%d net_epoch=%lu\n",ltePhaseName(m.phase),dn[int(m.data)],lteTok(m.model).c_str(),lteTok(m.operatorName).c_str(),m.rat,lteTok(m.ip).c_str(),m.csq,lteTok(m.imei).c_str(),lteTok(m.iccid).c_str(),lteTok(m.imsi).c_str(),lteTok(m.firmware).c_str(),lteTok(c.system).c_str(),lteTok(c.mccMnc).c_str(),lteTok(c.band).c_str(),c.earfcn,c.pci,long(c.cellId),c.tac,c.rsrp,c.rsrq10,c.rssi,c.snr,m.udpPackets?"pkt":"buf",int(m.ratApplied),int(m.psmApplied),int(m.edrxApplied),(unsigned long)m.netEpoch);}
static void lteSettingsPrint(){
 auto s=device::lteSettingsCopy();
 Serial.printf("LTE_SETTINGS modem=%d network=%s roaming=%d pin=%s apn=%s apnuser=%s apnpass=%s rat=%s dns1=%s dns2=%s clock=%d psm=%d tau=%lu active=%lu edrx=%d edrxv=%d\n",s.modem,s.network==device::NetMode::WifiOnly?"wifi":s.network==device::NetMode::CellOnly?"cell":"wifi-cell",s.roaming,s.pin.empty()?"-":"set",lteTok(s.apn).c_str(),lteTok(s.apnUser).c_str(),s.apnPass.empty()?"-":"set",device::ratModeName(s.rat),lteTok(s.dns1).c_str(),lteTok(s.dns2).c_str(),s.clockSync,s.psm,(unsigned long)s.psmTauS,(unsigned long)s.psmActiveS,s.edrx,int(s.edrxCode));}
static void lteSetPrint(const std::string &key,const std::string &value){
 auto s=device::lteSettingsCopy();std::string why;
 if(!device::lteSetField(s,key,value,why))Serial.printf("LTE_SET ok=0 key=%s error=%s\n",key.c_str(),why.c_str());
 else if(!device::lteApply(s))Serial.printf("LTE_SET ok=0 key=%s error=Save failed\n",key.c_str());
 else Serial.printf("LTE_SET ok=1 key=%s\n",key.c_str());}
static void lteUdpProbe(const std::string &host,uint16_t port){
 device::lte::UdpSocket u;if(!u.open()){Serial.println("LTE_UDP_PROBE ok=0 error=UDP open failed");return;}
 const uint8_t a[4]={0x40,0x00,0x4D,0x4D},b[4]={0x40,0x00,0x4D,0x4E};
 if(!u.sendTo(host,port,a,4)||!u.sendTo(host,port,b,4)){Serial.println("LTE_UDP_PROBE ok=0 error=UDP send failed");return;}
 vTaskDelay(pdMS_TO_TICKS(3000));// no reads meanwhile: a module without packet mode merges what piles up
 std::string sizes;int n=0;bool merged=false;uint8_t buf[1500];uint32_t t0=millis();
 while(millis()-t0<5000){int r=u.receive(buf,sizeof buf);if(r<=0)break;n++;if(r>4)merged=true;sizes+=(sizes.empty()?"":",")+std::to_string(r);}
 Serial.printf("LTE_UDP_PROBE ok=%d udp=%s received=%d sizes=%s merged=%d\n",n>=1,device::modemStatus().udpPackets?"pkt":"buf",n,sizes.empty()?"-":sizes.c_str(),merged);}
// Connects to the URI's server (psk: the main loop's snapshot for coaps://, null when none) and runs fn; prints COAP_RESP ok=0 when it cannot.
static void lteCoapSession(const std::string &uri,const device::CoapSecurity *psk,const std::function<void(device::CoapClient&)> &fn){
 bool secure=uri.compare(0,8,"coaps://")==0;
 if(secure&&!psk){Serial.println("COAP_RESP ok=0 error=coaps needs: coap psk <identity> <secret>");return;}
 device::CoapClient cl;std::string why;
 if(!cl.connect(uri,secure?psk:nullptr,why)){Serial.printf("COAP_RESP ok=0 error=%s\n",why.c_str());return;}
 fn(cl);}
static std::string lteTarget(const std::string &uri){size_t a=uri.find("://");size_t p=a==std::string::npos?a:uri.find_first_of("/?",a+3);return p==std::string::npos?std::string("/"):uri[p]=='?'?"/"+uri.substr(p):uri.substr(p);}
static void lteCoapRequest(const std::string &method,const std::string &uri,std::string payload,const device::CoapSecurity *psk){
 uint8_t code=method=="get"?coap::Get:method=="delete"?coap::Delete:method=="post"?coap::Post:coap::Put;
 if(payload.size()>1&&payload[0]=='*'){unsigned long n=strtoul(payload.c_str()+1,nullptr,10);if(n>=1&&n<=65536){payload.assign(n,'A');for(size_t i=0;i<n;i++)payload[i]=char('A'+i%26);}}
 int format=code==coap::Post||code==coap::Put?coap::Format::Text:coap::Format::None;
 lteCoapSession(uri,psk,[&](device::CoapClient &cl){
  coap::Message resp;auto r=cl.call(code,lteTarget(uri),payload,format,resp,120000);
  if(r!=coap::Result::Ok){Serial.printf("COAP_RESP ok=0 error=%s\n",coap::resultName(r));return;}
  Serial.printf("COAP_RESP ok=1 code=%s format=%d bytes=%u via=%s payload=%s\n",coap::codeString(resp.code).c_str(),resp.contentFormat(),unsigned(resp.payload.size()),cl.path()==device::NetPath::Wifi?"wifi":"cell",lteEsc(resp.payload,256).c_str());});}
static void lteCoapObserve(const std::string &uri,int seconds,const device::CoapSecurity *psk){
 lteCoapSession(uri,psk,[&](device::CoapClient &cl){
  int n=0;bool over=false;std::string reason="cancelled";
  int id=cl.observe(lteTarget(uri),[&](coap::Result r,const coap::Message &m,bool reg){
   if(r==coap::Result::Cancelled)return;
   if(r!=coap::Result::Ok){over=true;reason=coap::resultName(r);return;}
   n++;Serial.printf("COAP_NOTIFY n=%d code=%s bytes=%u payload=%s\n",n,coap::codeString(m.code).c_str(),unsigned(m.payload.size()),lteEsc(m.payload,256).c_str());
   if(!reg){over=true;reason=coap::resultName(r);}});
  if(id<0){Serial.println("COAP_OBSERVE_END notifications=0 reason=bad-request");return;}
  uint32_t t0=millis();
  while(!over&&millis()-t0<uint32_t(seconds)*1000){cl.poll();vTaskDelay(pdMS_TO_TICKS(10));}
  if(!over){cl.cancel(id);for(int i=0;i<30;i++){cl.poll();vTaskDelay(pdMS_TO_TICKS(10));}}// let the cancel request leave
  Serial.printf("COAP_OBSERVE_END notifications=%d reason=%s\n",n,reason.c_str());});}
static void lteCoapPing(const std::string &uri,const device::CoapSecurity *psk){
 lteCoapSession(uri,psk,[&](device::CoapClient &cl){
  bool fin=false;coap::Result res=coap::Result::Timeout;uint32_t t0=millis(),rtt=0;
  int id=cl.ping([&](coap::Result r,const coap::Message &){res=r;rtt=millis()-t0;fin=true;});
  while(id>0&&!fin&&millis()-t0<30000){cl.poll();vTaskDelay(pdMS_TO_TICKS(10));}
  Serial.printf("COAP_PING ok=%d rtt_ms=%lu\n",fin&&res==coap::Result::Ok,(unsigned long)rtt);});}
bool lteSerial(const String &line){
 std::string rest=line.c_str();std::string cmd=lteWord(rest);
 if(cmd!="lte"&&cmd!="coap")return false;
 std::string sub=lteWord(rest);
 if(cmd=="lte"){
  if(sub=="status"&&rest.empty()){lteStatusPrint();return true;}
  if(sub=="settings"&&rest.empty()){lteSettingsPrint();return true;}
  if(sub=="set"){std::string key=lteWord(rest);if(!key.empty()){while(!rest.empty()&&rest.back()==' ')rest.pop_back();lteSetPrint(key,rest);return true;}}
  else if(sub=="dns"){std::string host=lteWord(rest);if(!host.empty()){lteCliRun([host]{std::string ip;if(device::lte::resolve(host,ip))Serial.printf("LTE_DNS ok=1 host=%s ip=%s\n",host.c_str(),ip.c_str());else Serial.printf("LTE_DNS ok=0 host=%s error=DNS lookup failed\n",host.c_str());});return true;}}
  else if(sub=="ping"){std::string host=lteWord(rest);int count=atoi(lteWord(rest).c_str());if(!host.empty()){if(count<=0)count=4;
   lteCliRun([host,count]{auto p=device::lte::ping(host,count);Serial.printf("LTE_PING ok=%d host=%s ip=%s sent=%d received=%d lost=%d min=%d avg=%d max=%d\n",p.ok,host.c_str(),lteTok(p.ip).c_str(),p.sent,p.received,p.lost,p.minMs,p.avgMs,p.maxMs);});return true;}}
  else if(sub=="udp"&&lteWord(rest)=="probe"){std::string host=lteWord(rest);std::string ps=lteWord(rest);int port=ps.empty()?5683:atoi(ps.c_str());if(!host.empty()&&port>=1&&port<=65535){lteCliRun([host,port]{lteUdpProbe(host,uint16_t(port));});return true;}}
  Serial.println("LTE_USAGE lte status | lte settings | lte set <key> [value] | lte dns <host> | lte ping <host> [count] | lte udp probe <host> [port]");return true;}
 if(sub=="psk"){
  std::string id=lteWord(rest);
  if(id=="clear"&&rest.empty()){lteCliPsk=device::CoapSecurity();lteCliHasPsk=false;Serial.println("COAP_PSK cleared");return true;}
  if(!id.empty()&&!rest.empty()){lteCliPsk=device::CoapSecurity();lteCliPsk.pskIdentity=id;lteCliPsk.psk=rest;lteCliHasPsk=true;Serial.println("COAP_PSK ok=1");return true;}}
 else if(sub=="get"||sub=="delete"||sub=="post"||sub=="put"){
  std::string uri=lteWord(rest);bool body=sub=="post"||sub=="put";
  if(!uri.empty()&&(!body||!rest.empty())){device::CoapSecurity sec=lteCliPsk;bool has=lteCliHasPsk;lteCliRun([sub,uri,rest,sec,has]{lteCoapRequest(sub,uri,rest,has?&sec:nullptr);});return true;}}
 else if(sub=="observe"){std::string uri=lteWord(rest);int sec=atoi(lteWord(rest).c_str());if(!uri.empty()&&sec>=1&&sec<=600){device::CoapSecurity ps=lteCliPsk;bool has=lteCliHasPsk;lteCliRun([uri,sec,ps,has]{lteCoapObserve(uri,sec,has?&ps:nullptr);});return true;}}
 else if(sub=="ping"){std::string uri=lteWord(rest);if(!uri.empty()){device::CoapSecurity sec=lteCliPsk;bool has=lteCliHasPsk;lteCliRun([uri,sec,has]{lteCoapPing(uri,has?&sec:nullptr);});return true;}}
 Serial.println("COAP_USAGE coap get|delete <uri> | coap post|put <uri> <payload|*n> | coap observe <uri> <seconds 1-600> | coap ping <uri> | coap psk <identity> <secret>|clear");return true;}
