#include "services/lte.h"
#include "services/modem.h"
#include "services/modem_at.h"
#include "services/modem_link.h"
#include <Arduino.h>
#include <esp_system.h>
#include <algorithm>
#include <atomic>
#include <string.h>
namespace device {
namespace lte {
static std::atomic<uint16_t> linksUsed{0};// bit i: link i belongs to a socket object
static int allocLink(){for(int i=0;i<modem::Links;i++){uint16_t bit=uint16_t(1u<<i);if(!(linksUsed.fetch_or(bit)&bit))return i;}return -1;}
static void freeLink(int l){linksUsed.fetch_and(uint16_t(~(1u<<l)));}
static bool linkAlive(int l){bool a=false;modem_link::withEngine([&](modem::Engine &e){a=e.linkOpen(l)||e.linkData(l);});return a;}
static bool linkWaiting(int l){bool a=false;modem_link::withEngine([&](modem::Engine &e){a=e.linkData(l);});return a;}
static void linkDead(int l){modem_link::withEngine([&](modem::Engine &e){e.linkClosed(l);});}
// AT+CIPCLOSE, then forget the link in the engine and release its number.
static void closeLink(int l){
 modem::Cmd c;c.text="AT+CIPCLOSE="+std::to_string(l);c.timeoutMs=5000;c.after="+CIPCLOSE:";c.afterMs=8000;std::string r;modem_link::exec(c,15000,r);
 modem_link::withEngine([&](modem::Engine &e){e.linkClosed(l);e.linkDrained(l);});freeLink(l);}
// AT+CIPOPEN of the given command text on link l; the engine learns of the link inside done (under the engine lock) so no URC can slip in between.
static bool openLink(int l,const std::string &text,uint32_t afterMs,uint32_t waitMs){
 modem::Cmd c;c.text=text;c.timeoutMs=10000;c.after="+CIPOPEN:";c.afterMs=afterMs;
 c.done=[l](bool ok,const std::string &r){if(ok&&modem_at::cipOpenOk(r,l))modem_link::engineInDone()->linkOpened(l);};
 std::string r;return modem_link::exec(c,waitMs,r)&&modem_at::cipOpenOk(r,l);}
// A send of n payload bytes at the '>' prompt; true when the module confirmed all n.
static bool sendLink(const std::string &text,const uint8_t *data,size_t n){
 modem::Cmd c;c.text=text;c.payload.assign(reinterpret_cast<const char*>(data),n);c.prompt=true;c.timeoutMs=20000;c.after="+CIPSEND:";c.afterMs=20000;
 std::string r;return modem_link::exec(c,45000,r)&&modem_at::cipSendConfirmed(r)==int(n);}
// AT+CIPRXGET=2: at most min(cap,1500) bytes; false when the module refused or the reply is torn.
static int recvLink(int l,uint8_t *out,size_t cap){
 modem::Cmd c;c.text=modem_at::rxGetCommand(l,std::min<size_t>(cap,1500));c.rawPrefix="+CIPRXGET: 2,";c.timeoutMs=8000;
 // the ready flag clears inside done (under the engine lock) so a +CIPRXGET: 1 URC arriving after the reply is never wiped
 c.done=[l](bool ok,const std::string &r){std::string d;int rest=0;if(!ok||(modem_at::parseRxGet(r,d,rest)&&rest<=0))modem_link::engineInDone()->linkDrained(l);};
 std::string r,data;int rest=0;
 if(!modem_link::exec(c,12000,r)||!modem_at::parseRxGet(r,data,rest))return 0;
 size_t have=std::min(cap,data.size());memcpy(out,data.data(),have);
 return int(have);}

bool TcpSocket::open(const std::string &host,uint16_t port,uint32_t timeoutMs){
 if(link>=0)close();
 if(!cellularDataUp()||!modem_at::atSafe(host)||host.empty())return false;
 int l=allocLink();if(l<0)return false;
 if(!openLink(l,modem_at::tcpOpenCommand(l,host,port),timeoutMs,timeoutMs+12000)){freeLink(l);return false;}
 link=l;return true;}
int TcpSocket::send(const uint8_t *data,size_t n){
 if(link<0)return -1;
 size_t done=0;while(done<n){size_t chunk=std::min<size_t>(n-done,1400);
  if(!sendLink(modem_at::tcpSendCommand(link,chunk),data+done,chunk)){linkDead(link);return -1;}done+=chunk;}
 return int(done);}
int TcpSocket::receive(uint8_t *out,size_t cap){return link<0||!cap||!waiting()?0:recvLink(link,out,cap);}
bool TcpSocket::alive() const{return link>=0&&linkAlive(link);}
bool TcpSocket::waiting() const{return link>=0&&linkWaiting(link);}
void TcpSocket::close(){if(link<0)return;closeLink(link);link=-1;}

bool UdpSocket::open(){
 if(link>=0)close();
 if(!cellularDataUp())return false;
 int l=allocLink();if(l<0)return false;
 for(int attempt=0;attempt<2;attempt++){
  uint16_t port=uint16_t(49152+esp_random()%16384);
  if(openLink(l,modem_at::udpOpenCommand(l,port),15000,30000)){link=l;return true;}}
 freeLink(l);return false;}
bool UdpSocket::sendTo(const std::string &host,uint16_t port,const uint8_t *data,size_t n){
 if(link<0||n<1||n>UdpMax||host.empty()||!modem_at::atSafe(host))return false;
 if(sendLink(modem_at::udpSendCommand(link,n,host,port),data,n))return true;
 linkDead(link);return false;}
int UdpSocket::receive(uint8_t *out,size_t cap){
 if(link<0||!linkAlive(link))return -1;
 if(!cap||!linkWaiting(link))return 0;
 return recvLink(link,out,cap);}
void UdpSocket::close(){if(link<0)return;closeLink(link);link=-1;}

bool resolve(const std::string &host,std::string &ipv4,uint32_t timeoutMs){
 if(validIpv4(host)){ipv4=host;return true;}
 if(!cellularDataUp()||host.empty()||host.size()>254||!modem_at::atSafe(host))return false;
 modem::Cmd c;c.text=modem_at::cdnsgipCommand(host);c.timeoutMs=timeoutMs;
 std::string r;return modem_link::exec(c,timeoutMs+2000,r)&&modem_at::parseCdnsgip(r,ipv4);}
PingResult ping(const std::string &host,int count,uint32_t timeoutMs){
 PingResult out;if(!cellularDataUp()||host.empty()||host.size()>254||!modem_at::atSafe(host))return out;
 count=std::max(1,std::min(count,5));
 uint32_t afterMs=std::max<uint32_t>(timeoutMs,uint32_t(count)*10000u+5000u);// each echo may wait its own 10 s
 modem::Cmd c;c.text=modem_at::cpingCommand(host,count);c.timeoutMs=9000;c.after="+CPING: 3";c.afterMs=afterMs;
 std::string r;modem_at::PingSummary p;if(!modem_link::exec(c,afterMs+12000,r))return out;
 modem_at::parseCping(r,p);out.ip=p.ip;out.sent=p.sent;out.received=p.received;out.lost=p.lost;out.minMs=p.minMs;out.avgMs=p.avgMs;out.maxMs=p.maxMs;out.ok=p.done&&p.received>0;return out;}
}
}
