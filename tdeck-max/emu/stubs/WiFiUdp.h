#pragma once
// Emulator UDP socket (host SOCK_DGRAM, non-blocking) with the Arduino-ESP32 WiFiUDP calls the firmware uses.
#include <Arduino.h>
#include <IPAddress.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cstring>
class WiFiUDP {
public:
 ~WiFiUDP(){stop();}
 uint8_t begin(uint16_t port){stop();fd=socket(AF_INET,SOCK_DGRAM,0);if(fd<0)return 0;fcntl(fd,F_SETFL,fcntl(fd,F_GETFL,0)|O_NONBLOCK);
  sockaddr_in a{};a.sin_family=AF_INET;a.sin_addr.s_addr=htonl(INADDR_ANY);a.sin_port=htons(port);if(bind(fd,reinterpret_cast<sockaddr*>(&a),sizeof a)){stop();return 0;}return 1;}
 void stop(){if(fd>=0)close(fd);fd=-1;}
 int beginPacket(IPAddress ip,uint16_t port){if(fd<0)return 0;String s=ip.toString();tx={};tx.sin_family=AF_INET;tx.sin_port=htons(port);if(inet_pton(AF_INET,s.c_str(),&tx.sin_addr)!=1)return 0;txLen=0;return 1;}
 size_t write(const uint8_t *d,size_t n){if(txLen+n>sizeof txBuf)n=sizeof txBuf-txLen;memcpy(txBuf+txLen,d,n);txLen+=n;return n;}
 int endPacket(){return fd>=0&&sendto(fd,txBuf,txLen,0,reinterpret_cast<sockaddr*>(&tx),sizeof tx)==ssize_t(txLen)?1:0;}
 int parsePacket(){if(fd<0)return 0;sockaddr_in a{};socklen_t l=sizeof a;ssize_t n=recvfrom(fd,rxBuf,sizeof rxBuf,0,reinterpret_cast<sockaddr*>(&a),&l);if(n<0){rxLen=rxAt=0;return 0;}
  rxLen=size_t(n);rxAt=0;peer=IPAddress(uint32_t(a.sin_addr.s_addr));peerPort=ntohs(a.sin_port);return int(n);}// s_addr is network order = IPAddress byte order
 int read(uint8_t *out,size_t n){size_t k=rxLen-rxAt<n?rxLen-rxAt:n;memcpy(out,rxBuf+rxAt,k);rxAt+=k;return int(k);}
 IPAddress remoteIP(){return peer;}
 uint16_t remotePort(){return peerPort;}
private:
 int fd=-1;sockaddr_in tx{};uint8_t txBuf[2048],rxBuf[2048];size_t txLen=0,rxLen=0,rxAt=0;IPAddress peer;uint16_t peerPort=0;
};
