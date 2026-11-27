#pragma once
// DTLS 1.2 client as a coap::Transport decorator over any datagram Transport (mbedTLS, PSK or certificate).
// Blocking handshake: call from a worker task, never the main loop. No mbedTLS types leak from this header.
#include "services/coap_endpoint.h"
#include <memory>
#include <string>
namespace coap {
struct DtlsConfig {
 std::string pskIdentity,psk;// PSK mode when pskIdentity is non-empty; psk is the raw key
 const char *caPem=nullptr,*certPem=nullptr,*keyPem=nullptr;// certificate mode when no PSK and caPem is set
 std::string hostname;uint32_t handshakeTimeoutMs=60000;
 uint32_t (*clockMs)()=nullptr;void (*sleepMs)(uint32_t)=nullptr;// both required
};
class DtlsTransport:public Transport{
public:
 explicit DtlsTransport(Transport &inner);
 ~DtlsTransport();
 bool handshake(const DtlsConfig &cfg,std::string &why);
 bool send(const uint8_t *data,size_t n) override;
 int receive(uint8_t *out,size_t cap) override;
private:
 struct State;
 std::unique_ptr<State> s;
 Transport &inner;
};
}
