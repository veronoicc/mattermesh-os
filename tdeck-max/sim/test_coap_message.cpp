// Host test: CoAP codec. g++ -std=c++17 -O2 -Isrc sim/test_coap_message.cpp
#include <cassert>
#include <cstdio>
#include "services/coap_message.h"
using namespace coap;
static std::string enc(const Message &m){std::string o;assert(encode(m,o));return o;}
static bool dec(const std::string &s,Message &m){return decode((const uint8_t*)s.data(),s.size(),m);}
static std::string S(const char *p,size_t n){return std::string(p,n);}
int main(){
  Message m;m.type=Type::Con;m.code=Get;m.id=0x1234;m.token=S("\x01\x02",2);m.add(Opt::UriPath,"test");
  assert(enc(m)==S("\x42\x01\x12\x34\x01\x02\xB4test",11));
  Message d;assert(dec(enc(m),d));assert(d.type==Type::Con&&d.code==Get&&d.id==0x1234&&d.token==m.token&&d.path()=="/test"&&d.payload.empty());
  Message s;s.add(Opt::UriPath,"a");s.addUint(Opt::Size1,300);
  std::string e=enc(s);assert(e.substr(4)==S("\xB1""a\xD2\x24\x01\x2C",6));
  uint32_t u;assert(s.uintValue(Opt::Size1,u)&&u==300);
  size_t lens[]={12,13,268,269,300};
  for(size_t l:lens){Message x;x.code=Get;x.add(Opt::ETag,std::string(l,'x'));x.add(Opt::Size1,"y");Message y;assert(dec(enc(x),y));assert(y.options.size()==2&&y.options[0].value.size()==l&&y.options[1].number==60);}
  {Message x;x.add(Opt::UriQuery,"q");x.add(Opt::UriPath,"p");assert(x.options[0].number==Opt::UriPath);std::string b=enc(x);assert(b[4]==char(0xB1)&&b[5]=='p');}
  {Message x;x.code=Get;x.add(2000,"z");Message y;assert(dec(enc(x),y)&&y.options[0].number==2000);}
  {Message x;x.code=Content;x.payload="hi";std::string b=enc(x);assert(b.substr(b.size()-3)==S("\xFF""hi",3));Message y;assert(dec(b,y)&&y.payload=="hi");}
  {Message x;x.token="123456789";std::string o;assert(!encode(x,o));}
  assert(!dec(S("\x40\x01\x12\x34\xFF",5),d));
  assert(!dec(S("\x40\x00\x12\x34\xFF",5),d));
  assert(!dec(S("\x49\x01\x12\x34",4),d));
  assert(!dec(S("\x80\x01\x12\x34",4),d));
  assert(!dec(S("\x40\x01\x12\x34\xF1",5),d));
  assert(!dec(S("\x40\x20\x12\x34",4),d));
  assert(!dec(S("\x40\x01\x12",3),d));
  assert(!dec(S("\x41\x00\x12\x34\x01",5),d));
  assert(!dec(S("\x40\x01\x12\x34\xB4te",7),d));
  assert(dec(S("\x40\x00\x12\x34",4),d)&&d.code==Empty);
  assert(encodeUint(0)==""&&encodeUint(256)==S("\x01\x00",2));
  assert(!decodeUint(S("\1\2\3\4\5",5),u));
  {Block b;b.num=0;b.more=true;b.szx=6;assert(encodeBlock(b)==S("\x0E",1));}
  {Block b;b.num=5;b.more=false;b.szx=2;assert(encodeBlock(b)==S("\x52",1));}
  {Block b;b.num=16;b.more=true;b.szx=6;assert(encodeBlock(b)==S("\x01\x0E",2));Block c;assert(decodeBlock(encodeBlock(b),c)&&c.num==16&&c.more&&c.szx==6&&c.size()==1024);}
  {Block b;assert(!decodeBlock(S("\x07",1),b));assert(!decodeBlock(S("\1\2\3\4",4),b));}
  Uri r;
  assert(parseUri("coap://coap.me/test",r)&&!r.secure&&r.host=="coap.me"&&r.port==5683&&r.path.size()==1&&r.path[0]=="test"&&r.query.empty());
  assert(parseUri("coaps://1.2.3.4:5000/a/b?x=1&y",r)&&r.secure&&r.port==5000&&r.path.size()==2&&r.query.size()==2&&r.query[0]=="x=1"&&r.query[1]=="y");
  assert(parseUri("coaps://h/",r)&&r.port==5684);
  assert(parseUri("coap://h/%7Euser",r)&&r.path[0]=="~user");
  assert(parseUri("coap://h/a/",r)&&r.path.size()==2&&r.path[0]=="a"&&r.path[1]=="");
  assert(parseUri("coap://h",r)&&r.path.empty());
  assert(parseUri("coap://h/",r)&&r.path.empty());
  assert(!parseUri("http://h/",r)&&!parseUri("coap://h/#f",r)&&!parseUri("coap://[::1]/",r)&&!parseUri("coap://h:70000/",r)&&!parseUri("coap://u@h/",r));
  assert(!parseUri("coap:///x",r)&&!parseUri("coap://h:0/",r)&&!parseUri("coap://h/%zz",r)&&!parseUri("coap://h/%7",r));
  {Uri t;assert(parseTarget("/p/q?x=1",t)&&t.path.size()==2&&t.query.size()==1);assert(!parseTarget("p",t)&&!parseTarget("/a#b",t));assert(parseTarget("/",t)&&t.path.empty());}
  {Uri a;parseUri("coap://coap.me/x?k",a);Message x;applyTarget(x,a,true);assert(x.find(Opt::UriHost)&&x.find(Opt::UriHost)->value=="coap.me"&&x.options.size()==3);
   Message y;applyTarget(y,a,false);assert(!y.find(Opt::UriHost));
   Uri b;parseUri("coap://1.2.3.4/x",b);Message z;applyTarget(z,b,true);assert(!z.find(Opt::UriHost)&&z.options.size()==1&&!z.find(Opt::UriPort));}
  assert(codeString(0x84)=="4.04"&&codeString(Content)=="2.05");
  puts("PASS: coap message codec, options, blocks, URIs");
}
