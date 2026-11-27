#include "services/coap_client.h"
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "services/lte.h"
#include "services/modem.h"
namespace device {
namespace {
uint32_t rng(){return esp_random();}
uint32_t nowMs(){return uint32_t(millis());}
void sleepMs(uint32_t ms){vTaskDelay(pdMS_TO_TICKS(ms));}
uint16_t randomPort(){return uint16_t(49152+esp_random()%16384);}
// Datagrams from the server only; anything else arriving on the socket is dropped.
struct WifiUdp:coap::Transport {
 WiFiUDP udp;IPAddress ip;uint16_t port;
 WifiUdp(IPAddress ip,uint16_t port):ip(ip),port(port){}
 bool begin(){return udp.begin(randomPort())!=0;}
 bool send(const uint8_t *d,size_t n)override{return udp.beginPacket(ip,port)==1&&udp.write(d,n)==n&&udp.endPacket()==1;}
 int receive(uint8_t *out,size_t cap)override{
  if(WiFi.status()!=WL_CONNECTED)return -1;
  for(int n;(n=udp.parsePacket())>0;){int got=udp.read(out,cap);if(uint32_t(udp.remoteIP())==uint32_t(ip)&&udp.remotePort()==port)return got>0?got:0;}
  return 0;}
};
struct LteUdp:coap::Transport {
 lte::UdpSocket sock;std::string host;uint16_t port;
 LteUdp(const std::string &host,uint16_t port):host(host),port(port){}
 bool send(const uint8_t *d,size_t n)override{return sock.sendTo(host,port,d,n);}
 int receive(uint8_t *out,size_t cap)override{return sock.receive(out,cap);}
};
}
bool CoapClient::connect(const std::string &serverUri,const CoapSecurity *security,std::string &why){
 close();
 if(!coap::parseUri(serverUri,server)){why="Bad CoAP URI";return false;}
 via=netPath();
 if(via==NetPath::None){why="No network";return false;}
 std::string ip;
 if(via==NetPath::Wifi){IPAddress a;if(WiFi.hostByName(server.host.c_str(),a)!=1){why="DNS lookup failed";via=NetPath::None;return false;}ip=a.toString().c_str();}
 else if(!lte::resolve(server.host,ip)){why="DNS lookup failed";via=NetPath::None;return false;}
 if(via==NetPath::Wifi){IPAddress a;a.fromString(ip.c_str());std::unique_ptr<WifiUdp> t(new WifiUdp(a,server.port));if(!t->begin()){why="UDP socket failed";via=NetPath::None;return false;}raw=std::move(t);}
 else{std::unique_ptr<LteUdp> t(new LteUdp(ip,server.port));if(!t->sock.open()){why="UDP socket failed";via=NetPath::None;return false;}raw=std::move(t);}
 coap::Transport *top=raw.get();
 if(server.secure){
  if(!security){why="coaps needs credentials";close();return false;}
  coap::DtlsConfig c;c.pskIdentity=security->pskIdentity;c.psk=security->psk;c.caPem=security->caPem;c.certPem=security->certPem;c.keyPem=security->keyPem;
  c.hostname=server.host;c.clockMs=nowMs;c.sleepMs=sleepMs;
  dtls.reset(new coap::DtlsTransport(*raw));// a fresh object per connect: handshake is single-use
  if(!dtls->handshake(c,why)){close();return false;}
  top=dtls.get();}
 ep.reset(new coap::Endpoint(*top,rng,params));
 return true;}
void CoapClient::close(){ep.reset();dtls.reset();raw.reset();via=NetPath::None;}// endpoint, then DTLS (close_notify goes out through raw), then raw
bool CoapClient::build(coap::Message &m,uint8_t method,const std::string &target){
 coap::Uri t;if(!ep||!coap::parseTarget(target,t))return false;
 t.host=server.host;m.code=method;coap::applyTarget(m,t,true);return true;}
int CoapClient::request(uint8_t method,const std::string &target,const std::string &payload,int format,bool confirmable,coap::ResponseHandler done){
 coap::Message m;if(!build(m,method,target))return -1;
 if(format>=0)m.addUint(coap::Opt::ContentFormat,uint32_t(format));
 m.payload=payload;return ep->request(m,confirmable,done,nowMs());}
int CoapClient::observe(const std::string &target,coap::ObserveHandler h){coap::Message m;if(!build(m,coap::Get,target))return -1;return ep->observe(m,h,nowMs());}
int CoapClient::ping(coap::ResponseHandler done){return ep?ep->ping(done,nowMs()):-1;}
void CoapClient::cancel(int id){if(ep)ep->cancel(id,nowMs());}
void CoapClient::poll(){if(ep)ep->poll(nowMs());}
coap::Result CoapClient::call(uint8_t method,const std::string &target,const std::string &payload,int format,coap::Message &response,uint32_t timeoutMs){
 bool fin=false;coap::Result res=coap::Result::Timeout;
 int id=request(method,target,payload,format,true,[&](coap::Result r,const coap::Message &m){res=r;if(r==coap::Result::Ok)response=m;fin=true;});
 if(id<0)return ep?coap::Result::TooLarge:coap::Result::TransportError;
 uint32_t t0=nowMs();
 while(!fin){
  if(nowMs()-t0>=timeoutMs){cancel(id);res=coap::Result::Timeout;break;}
  poll();if(!fin)sleepMs(10);}
 return res;}
}
