// Emulated SIMCom A7682E AT modem on Serial1. It powers up like the board: the XL9555 6609_EN pin (P00) supplies it, a
// PWRKEY_EN (P10) press of about a second starts it, and it answers AT after 3 s ("RDY" first). SIM ready after 4 s, LTE
// registration after 6 s on "Emu Mobile" with CSQ 21, a data bearer (+NETOPEN) that always opens. UDP sockets (AT+CIPOPEN "UDP") are bridged
// to host UDP sockets, in packet mode after AT+CIPCCFG with <udpRecvmode>=1; TCP never leaves the PC: "+CIPOPEN: n,11" (DNS failure), so TCP stays Wi-Fi only.
// Text messages: UCS2 text mode like the device (hex UTF-16BE numbers and bodies); AT+CMGS sends are logged as EMU_SMS_SENT.
#include "modem_a76xx.h"
#ifdef MM_BOARD_MAX
#include "max_devices.h"
#endif
#include "services/modem_at.h"
#include <Arduino.h>
#include <HardwareSerial.h>
#include <emu_hal.h>
#include <algorithm>
#include <cstdio>
#include <deque>
#include <mutex>
#include <vector>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
namespace modememu {
namespace {
constexpr uint32_t KeyHoldMs=900,BootMs=3000,SimMs=4000,NetMs=6000;
struct Sms {int index;bool unread;std::string number,text,scts;};
bool present=true;std::mutex mutex;bool on=false,echo=true,keyHeld=false,prompt=false;uint32_t keyAt=0,bootAt=0;std::string line,pendingNumber;std::vector<Sms> store;int nextIndex=1;bool netOpen=false;
constexpr int Links=10;
struct Udp {int fd=-1;std::deque<std::string> q;bool notified=false;};
Udp udp[Links];bool udpPackets=false,ctzr=false,nitzOut=false;int sendLink=-1;size_t sendLen=0;std::string sendHost;int sendPort=0;
void udpClose(int i){if(udp[i].fd>=0)close(udp[i].fd);udp[i]=Udp();}
void udpCloseAll(){for(int i=0;i<Links;i++)udpClose(i);sendLink=-1;}
bool resolve(const std::string &h,in_addr &a){addrinfo hints{},*r=nullptr;hints.ai_family=AF_INET;if(getaddrinfo(h.c_str(),nullptr,&hints,&r)!=0||!r)return false;a=reinterpret_cast<sockaddr_in*>(r->ai_addr)->sin_addr;freeaddrinfo(r);return true;}
std::string fields(const std::string &c,size_t from,std::vector<std::string> &f){f.clear();std::string cur;bool q=false;for(size_t i=from;i<c.size();i++){char ch=c[i];if(ch=='"')q=!q;else if(ch==','&&!q){f.push_back(cur);cur.clear();}else cur+=ch;}f.push_back(cur);return "";}
void out(const std::string &s){Serial1.feed(reinterpret_cast<const uint8_t*>(s.data()),s.size());}
void ok(const std::string &body=""){out(body.empty()?"\r\nOK\r\n":"\r\n"+body+"\r\n\r\nOK\r\n");}
bool powered(){
#ifdef MM_BOARD_MAX
 return maxdev::ioLevel(0);
#else
 return true;
#endif
}
bool key(){
#ifdef MM_BOARD_MAX
 return maxdev::ioLevel(8);
#else
 return false;
#endif
}
uint32_t up(){return millis()-bootAt;}
std::string scts(){time_t t=time(nullptr);tm u;gmtime_r(&t,&u);char b[32];snprintf(b,sizeof b,"%02d/%02d/%02d,%02d:%02d:%02d+00",u.tm_year%100,u.tm_mon+1,u.tm_mday,u.tm_hour,u.tm_min,u.tm_sec);return b;}
std::string cclk(){return "+CCLK: \""+scts()+"\"";}
void add(const std::string &number,const std::string &text){Sms m{nextIndex++,true,number,text,scts()};store.push_back(m);out("\r\n+CMTI: \"SM\","+std::to_string(m.index)+"\r\n");}
void command(const std::string &c){
 if(c.empty())return;
 if(echo&&c!="ATE0")out(c+"\r");
 if(c=="AT"||c=="ATE0"){if(c=="ATE0")echo=false;ok();}
 else if(c=="ATI")ok("Manufacturer: SIMCOM INCORPORATED\r\nModel: A7682E\r\nRevision: A7682E-EMU_V1.0\r\nIMEI: 860000000000000");
 else if(c=="AT+CPIN?"){if(up()<SimMs)out("\r\n+CME ERROR: 14\r\n");else ok("+CPIN: READY");}
 else if(c=="AT+CEREG?")ok(up()<NetMs?"+CEREG: 0,2":"+CEREG: 0,1,\"0001\",\"00000001\",7");
 else if(c=="AT+CREG?")ok("+CREG: 0,0");
 else if(c=="AT+CSQ")ok(up()<NetMs?"+CSQ: 99,99":"+CSQ: 21,99");
 else if(c=="AT+COPS?")ok(up()<NetMs?"+COPS: 0":"+COPS: 0,0,\"Emu Mobile\",7");
 else if(c=="AT+NETOPEN"){if(netOpen)out("\r\n+IP ERROR: Network is already opened\r\n\r\nERROR\r\n");else{netOpen=true;out("\r\nOK\r\n\r\n+NETOPEN: 0\r\n");}}
 else if(c=="AT+NETCLOSE"){netOpen=false;udpCloseAll();out("\r\nOK\r\n\r\n+NETCLOSE: 0\r\n");}
 else if(c=="AT+IPADDR")ok("+IPADDR: 10.64.0.2");
 else if(c.rfind("AT+CIPCCFG=",0)==0){std::vector<std::string> f;fields(c,11,f);udpPackets=f.size()>=8&&f[7]=="1";ok();}
 else if(c.rfind("AT+CIPOPEN=",0)==0){
  std::vector<std::string> f;fields(c,11,f);int link=atoi(f[0].c_str());
  if(f.size()<2||f[1]!="UDP"||link<0||link>=Links){out("\r\nOK\r\n\r\n+CIPOPEN: "+std::to_string(link)+",11\r\n");return;}
  udpClose(link);int fd=socket(AF_INET,SOCK_DGRAM|SOCK_NONBLOCK,0);sockaddr_in a{};a.sin_family=AF_INET;a.sin_addr.s_addr=htonl(INADDR_ANY);
  if(fd>=0&&bind(fd,reinterpret_cast<sockaddr*>(&a),sizeof a)==0){udp[link].fd=fd;out("\r\nOK\r\n\r\n+CIPOPEN: "+std::to_string(link)+",0\r\n");}
  else{if(fd>=0)close(fd);out("\r\nOK\r\n\r\n+CIPOPEN: "+std::to_string(link)+",4\r\n");}}
 else if(c.rfind("AT+CIPSEND=",0)==0){
  std::vector<std::string> f;fields(c,11,f);int link=atoi(f[0].c_str());
  if(f.size()!=4||link<0||link>=Links||udp[link].fd<0){out("\r\nERROR\r\n");return;}
  sendLink=link;sendLen=size_t(atoi(f[1].c_str()));sendHost=f[2];sendPort=atoi(f[3].c_str());prompt=true;line.clear();out("\r\n>");}
 else if(c.rfind("AT+CIPRXGET=2,",0)==0){
  int link=0,len=0;sscanf(c.c_str()+14,"%d,%d",&link,&len);
  if(link<0||link>=Links||udp[link].q.empty()){out("\r\n+IP ERROR: No data\r\n\r\nERROR\r\n");return;}
  Udp &u=udp[link];std::string data;
  if(udpPackets){data=u.q.front().substr(0,size_t(len));u.q.pop_front();}
  else while(!u.q.empty()&&data.size()<size_t(len)){std::string &s=u.q.front();size_t n=std::min(size_t(len)-data.size(),s.size());data+=s.substr(0,n);if(n==s.size())u.q.pop_front();else s.erase(0,n);}
  size_t rest=0;for(auto &s:u.q)rest+=s.size();if(!rest)u.notified=false;
  out("\r\n+CIPRXGET: 2,"+std::to_string(link)+","+std::to_string(data.size())+","+std::to_string(rest)+"\r\n"+data+"\r\nOK\r\n");}
 else if(c.rfind("AT+CIPCLOSE=",0)==0){int link=atoi(c.c_str()+12);if(link>=0&&link<Links)udpClose(link);out("\r\nOK\r\n\r\n+CIPCLOSE: "+std::to_string(link)+",0\r\n");}
 else if(c.rfind("AT+CDNSGIP=\"",0)==0){std::string h=c.substr(12,c.size()-13);in_addr a;if(resolve(h,a))ok("+CDNSGIP: 1,\""+h+"\",\""+inet_ntoa(a)+"\"");else out("\r\n+CDNSGIP: 0,10\r\n\r\nERROR\r\n");}
 else if(c.rfind("AT+CPING=\"",0)==0){
  size_t q=c.find('"',10);std::string h=c.substr(10,q-10);std::vector<std::string> f;fields(c,q+2,f);int n=f.size()>1?atoi(f[1].c_str()):1;in_addr a;bool good=resolve(h,a);
  std::string r="\r\nOK\r\n";for(int i=0;i<n;i++)r+=good?"\r\n+CPING: 1,"+std::string(inet_ntoa(a))+",64,20,255\r\n":"\r\n+CPING: 2\r\n";
  r+=good?"\r\n+CPING: 3,"+std::to_string(n)+","+std::to_string(n)+",0,20,20,20\r\n":"\r\n+CPING: 3,"+std::to_string(n)+",0,"+std::to_string(n)+",0,0,0\r\n";out(r);}
 else if(c=="AT+CGSN")ok("860000000000000");
 else if(c=="AT+CICCID")ok("+ICCID: 8988000000000000001");
 else if(c=="AT+CIMI")ok("001010000000001");
 else if(c=="AT+CGMR")ok("+CGMR: A7682E-EMU_V1.0");
 else if(c=="AT+CPSI?")ok(up()<NetMs?"+CPSI: NO SERVICE,Online":"+CPSI: LTE,Online,001-01,0x0001,1,42,EUTRAN-BAND20,6300,5,5,25,60,40,12");
 else if(c=="AT+CCLK?")ok(nitzOut?cclk():"+CCLK: \"70/01/01,08:00:02+32\"");// an unset RTC until the network reports time
 else if(c=="AT+CTZR=1"){ctzr=true;ok();}
 else if(c.rfind("AT+CNMP=",0)==0||c.rfind("AT+CPSMS=",0)==0||c.rfind("AT+CEDRXS=",0)==0||c.rfind("AT+CDNSCFG=",0)==0)ok();
 else if(c=="AT+CMGL=\"ALL\""){std::string body;for(auto &m:store)body+="+CMGL: "+std::to_string(m.index)+(m.unread?",\"REC UNREAD\",\"":",\"REC READ\",\"")+modem_at::ucs2Hex(m.number)+"\",\"\",\""+m.scts+"\",145,"+std::to_string(m.text.size())+"\r\n"+modem_at::ucs2Hex(m.text)+"\r\n";for(auto &m:store)m.unread=false;out("\r\n"+body+"\r\nOK\r\n");}
 else if(c.rfind("AT+CMGD=",0)==0){int i=atoi(c.c_str()+8);for(size_t k=0;k<store.size();k++)if(store[k].index==i){store.erase(store.begin()+long(k));break;}ok();}
 else if(c.rfind("AT+CMGS=\"",0)==0){std::string hex=c.substr(9,c.size()-10),n;if(!modem_at::utf8FromUcs2Hex(hex,n))n=hex;pendingNumber=n;prompt=true;out("\r\n> ");}
 else if(c=="AT+CPOF"){on=false;udpCloseAll();ctzr=nitzOut=false;ok();}
 else ok();}
void onWrite(const uint8_t *d,size_t n){
 std::lock_guard<std::mutex> g(mutex);
 if(!present||!powered()||!on||up()<BootMs)return;
 for(size_t i=0;i<n;i++){
  if(prompt){line+=char(d[i]);
   if(sendLink>=0){if(line.size()==sendLen){bool okk=false;in_addr a;if(resolve(sendHost,a)){sockaddr_in to{};to.sin_family=AF_INET;to.sin_addr=a;to.sin_port=htons(uint16_t(sendPort));okk=sendto(udp[sendLink].fd,line.data(),line.size(),0,reinterpret_cast<sockaddr*>(&to),sizeof to)==ssize_t(line.size());}
    std::string n=std::to_string(sendLink),l=std::to_string(sendLen);prompt=false;sendLink=-1;line.clear();out("\r\nOK\r\n\r\n+CIPSEND: "+n+","+l+","+(okk?l:"-1")+"\r\n");}continue;}
   if(d[i]==0x1A){std::string hex=line.substr(0,line.size()-1),text;if(!modem_at::utf8FromUcs2Hex(hex,text))text=hex;printf("EMU_SMS_SENT number=%s text=%s\n",pendingNumber.c_str(),text.c_str());fflush(stdout);prompt=false;line.clear();out("\r\n+CMGS: 1\r\n\r\nOK\r\n");}continue;}
  if(d[i]=='\r'||d[i]=='\n'){std::string c=line;line.clear();command(c);}else line+=char(d[i]);}
}
void tick(){
 std::lock_guard<std::mutex> g(mutex);if(!present)return;
 bool p=powered(),k=key();uint32_t now=millis();
 if(!p){on=false;netOpen=false;keyHeld=false;udpCloseAll();ctzr=nitzOut=false;return;}
 if(k&&!keyHeld){keyHeld=true;keyAt=now;}
 if(!k&&keyHeld){keyHeld=false;if(!on&&now-keyAt>=KeyHoldMs){on=true;bootAt=now;echo=true;line.clear();prompt=false;udpCloseAll();ctzr=nitzOut=false;out("\r\nRDY\r\n");}}
 if(on&&ctzr&&!nitzOut&&up()>=NetMs){nitzOut=true;std::string s=scts();out("\r\n+CTZV: 0,\""+s.substr(0,s.size()-3)+"\",0\r\n");}
 for(int i=0;i<Links;i++){Udp &u=udp[i];if(u.fd<0)continue;char b[2048];ssize_t n;while((n=recv(u.fd,b,sizeof b,0))>0)u.q.emplace_back(b,size_t(n));
  if(!u.q.empty()&&!u.notified){u.notified=true;out("\r\n+CIPRXGET: 1,"+std::to_string(i)+"\r\n");}}
}
struct Planned {unsigned at;std::string text;bool done;};std::vector<Planned> planned;
void plannedTick(){std::lock_guard<std::mutex> g(mutex);if(!present||!on||up()<NetMs)return;uint32_t now=emu::millis32();for(auto &p:planned)if(!p.done&&now>=p.at){p.done=true;add("+39000111222",p.text);}}
}
void configure(bool on_){present=on_;}
void attach(){Serial1.emuOnWrite(onWrite);emu::addPumpHook(tick);emu::addPumpHook(plannedTick);}
void injectSms(const std::string &number,const std::string &text){std::lock_guard<std::mutex> g(mutex);if(present&&on)add(number,text);}
void scheduleSms(unsigned afterMs,const std::string &text){std::lock_guard<std::mutex> g(mutex);planned.push_back({afterMs,text,false});}
}
