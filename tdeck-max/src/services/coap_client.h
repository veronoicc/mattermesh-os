#pragma once
#include <memory>
#include <string>
#include "services/coap_dtls.h"
#include "services/coap_endpoint.h"
#include "services/coap_message.h"
#include "services/net_route.h"
// CoAP client over Wi-Fi UDP or LTE UDP (whichever netPath() picks when connect() runs), optionally secured by DTLS.
// Worker tasks only, never the main loop: connect() and call() block. One client per task: nothing here is locked.
// The link is fixed at connect(); when it dies, handlers get TransportError and the caller reconnects.
namespace device {
struct CoapSecurity {std::string pskIdentity,psk;const char *caPem=nullptr,*certPem=nullptr,*keyPem=nullptr;};
class CoapClient {
public:
 explicit CoapClient(const coap::Params &p=coap::Params()):params(p){}
 ~CoapClient(){close();}
 CoapClient(const CoapClient&)=delete;CoapClient &operator=(const CoapClient&)=delete;
 bool connect(const std::string &serverUri,const CoapSecurity *security,std::string &why);// coap://host[:port] or coaps://...; a path is ignored
 void close();
 bool connected() const{return bool(ep);}
 NetPath path() const{return via;}
 int request(uint8_t method,const std::string &target,const std::string &payload,int format,bool confirmable,coap::ResponseHandler done);// id>0 or -1
 int observe(const std::string &target,coap::ObserveHandler h);
 int ping(coap::ResponseHandler done);
 void cancel(int id);
 void poll();// every <=20 ms; handlers run inside it
 coap::Result call(uint8_t method,const std::string &target,const std::string &payload,int format,coap::Message &response,uint32_t timeoutMs=120000);// CON, blocking
private:
 bool build(coap::Message &m,uint8_t method,const std::string &target);
 coap::Params params;coap::Uri server;NetPath via=NetPath::None;
 // Destroyed bottom-up in close(): the endpoint uses top, the DTLS layer sends close_notify through the raw transport.
 std::unique_ptr<coap::Transport> raw;std::unique_ptr<coap::DtlsTransport> dtls;std::unique_ptr<coap::Endpoint> ep;
};
}
