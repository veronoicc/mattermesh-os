#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>
// LTE data API over the modem's AT sockets (links 0..9, shared by TCP and UDP), DNS and ping. Every call blocks the calling task until the
// module answers, so use it from worker tasks only, never the main loop. All of it needs the data bearer (cellularDataUp()).
namespace device {
namespace lte {
constexpr size_t UdpMax=1400;
class TcpSocket {
public:
 TcpSocket(){}
 ~TcpSocket(){close();}
 TcpSocket(const TcpSocket&)=delete;TcpSocket &operator=(const TcpSocket&)=delete;
 bool open(const std::string &host,uint16_t port,uint32_t timeoutMs);
 int send(const uint8_t *data,size_t n);// bytes sent; -1 on failure, after which the socket is dead
 int receive(uint8_t *out,size_t cap);// bytes read; 0 when nothing is waiting
 bool alive() const;// open, or closed by the peer with data still waiting
 bool waiting() const;// the module holds received bytes
 void close();
 bool isOpen() const{return link>=0;}
private:
 int link=-1;
};
// One datagram per receive() only when the module accepted AT+CIPCCFG udpRecvmode=1 (ModemStatus::udpPackets); otherwise the module may merge datagrams.
class UdpSocket {
public:
 UdpSocket(){}
 ~UdpSocket(){close();}
 UdpSocket(const UdpSocket&)=delete;UdpSocket &operator=(const UdpSocket&)=delete;
 bool open();
 bool sendTo(const std::string &host,uint16_t port,const uint8_t *data,size_t n);
 int receive(uint8_t *out,size_t cap);// one datagram truncated to cap; 0 when none; -1 when the link is closed
 void close();
 bool isOpen() const{return link>=0;}
private:
 int link=-1;
};
bool resolve(const std::string &host,std::string &ipv4,uint32_t timeoutMs=10000);// a dotted IPv4 host is returned unchanged
struct PingResult {bool ok=false;std::string ip;int sent=0,received=0,lost=0,minMs=0,avgMs=0,maxMs=0;};
PingResult ping(const std::string &host,int count=4,uint32_t timeoutMs=30000);
}
}
