// CoAP (RFC 7252) message codec, block option (RFC 7959) and URI parsing. Pure: no Arduino/FreeRTOS, host-testable.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string>
#include <vector>
namespace coap {
enum class Type:uint8_t {Con=0,Non=1,Ack=2,Rst=3};
constexpr uint8_t Empty=0,Get=1,Post=2,Put=3,Delete=4;
constexpr uint8_t Created=0x41,Deleted=0x42,Valid=0x43,Changed=0x44,Content=0x45,Continue=0x5F;
constexpr uint8_t BadRequest=0x80,NotFound=0x84,RequestEntityIncomplete=0x88,RequestEntityTooLarge=0x8D;
inline std::string codeString(uint8_t c){char b[8];b[0]=char('0'+(c>>5));b[1]='.';b[2]=char('0'+((c&31)/10));b[3]=char('0'+((c&31)%10));b[4]=0;return b;}
namespace Opt { constexpr uint16_t IfMatch=1,UriHost=3,ETag=4,IfNoneMatch=5,Observe=6,UriPort=7,LocationPath=8,UriPath=11,ContentFormat=12,MaxAge=14,UriQuery=15,Accept=17,LocationQuery=20,Block2=23,Block1=27,Size2=28,ProxyUri=35,ProxyScheme=39,Size1=60; }
namespace Format { constexpr int None=-1,Text=0,LinkFormat=40,Xml=41,OctetStream=42,Exi=47,Json=50,Cbor=60; }
// Minimal big-endian; 0 is the empty string (RFC 7252 §3.2).
inline std::string encodeUint(uint32_t v){std::string s;bool lead=true;for(int i=3;i>=0;i--){uint8_t b=uint8_t(v>>(8*i));if(lead&&!b)continue;lead=false;s+=char(b);}return s;}
inline bool decodeUint(const std::string &s,uint32_t &v){if(s.size()>4)return false;v=0;for(size_t i=0;i<s.size();i++)v=(v<<8)|uint8_t(s[i]);return true;}
struct Option {uint16_t number=0;std::string value;};
struct Message {
  Type type=Type::Con; uint8_t code=0; uint16_t id=0; std::string token, payload; std::vector<Option> options;
  void add(uint16_t number,const std::string &value){size_t i=options.size();while(i>0&&options[i-1].number>number)i--;Option o;o.number=number;o.value=value;options.insert(options.begin()+i,o);}
  void addUint(uint16_t number,uint32_t v){add(number,encodeUint(v));}
  const Option *find(uint16_t number) const {for(size_t i=0;i<options.size();i++)if(options[i].number==number)return &options[i];return nullptr;}
  bool uintValue(uint16_t number,uint32_t &v) const {const Option *o=find(number);return o&&decodeUint(o->value,v);}
  void remove(uint16_t number){for(size_t i=options.size();i>0;i--)if(options[i-1].number==number)options.erase(options.begin()+(i-1));}
  int contentFormat() const {uint32_t v;return uintValue(Opt::ContentFormat,v)?int(v):-1;}
  std::string path() const {std::string p;for(size_t i=0;i<options.size();i++)if(options[i].number==Opt::UriPath){p+='/';p+=options[i].value;}return p.empty()?"/":p;}
};
inline void putNibble(std::string &ext,uint32_t v,uint8_t &nib){
  if(v<13)nib=uint8_t(v);else if(v<269){nib=13;ext+=char(v-13);}else{nib=14;v-=269;ext+=char(v>>8);ext+=char(v&0xFF);}
}
inline bool encode(const Message &m,std::string &out){
  if(m.token.size()>8)return false;
  out.clear();out+=char(0x40|(uint8_t(m.type)<<4)|uint8_t(m.token.size()));out+=char(m.code);out+=char(m.id>>8);out+=char(m.id&0xFF);out+=m.token;
  uint16_t prev=0;
  for(size_t i=0;i<m.options.size();i++){
    const Option &o=m.options[i];if(o.value.size()>65804)return false;
    uint8_t dn,ln;std::string de,le;putNibble(de,uint32_t(o.number-prev),dn);putNibble(le,uint32_t(o.value.size()),ln);
    out+=char((dn<<4)|ln);out+=de;out+=le;out+=o.value;prev=o.number;
  }
  if(!m.payload.empty()){out+=char(0xFF);out+=m.payload;}
  return true;
}
inline bool decode(const uint8_t *d,size_t n,Message &m){
  if(n<4||(d[0]>>6)!=1)return false;
  size_t tkl=d[0]&15;if(tkl>8)return false;
  uint8_t code=d[1];if((code>>5)==1||(code>>5)>=6)return false;
  if(code==Empty&&(n!=4||tkl))return false;
  if(n<4+tkl)return false;
  Message r;r.type=Type(uint8_t((d[0]>>4)&3));r.code=code;r.id=uint16_t((d[2]<<8)|d[3]);r.token.assign((const char*)d+4,tkl);
  size_t p=4+tkl;uint32_t num=0;
  while(p<n){
    if(d[p]==0xFF){if(p+1>=n)return false;r.payload.assign((const char*)d+p+1,n-p-1);p=n;break;}
    uint32_t dn=d[p]>>4,ln=d[p]&15;p++;
    if(dn==15||ln==15)return false;
    for(int k=0;k<2;k++){
      uint32_t &v=k?ln:dn;
      if(v==13){if(p+1>n)return false;v=d[p]+13u;p++;}
      else if(v==14){if(p+2>n)return false;v=((uint32_t(d[p])<<8)|d[p+1])+269u;p+=2;}
    }
    num+=dn;if(num>65535||p+ln>n)return false;
    Option o;o.number=uint16_t(num);o.value.assign((const char*)d+p,ln);r.options.push_back(o);p+=ln;
  }
  m=r;return true;
}
struct Block {uint32_t num=0;bool more=false;uint8_t szx=6;size_t size() const {return size_t(16)<<szx;}};
inline std::string encodeBlock(const Block &b){return encodeUint((b.num<<4)|(b.more?8u:0u)|(b.szx&7));}
inline bool decodeBlock(const std::string &s,Block &b){
  uint32_t v;if(s.size()>3||!decodeUint(s,v))return false;
  if((v&7)==7)return false;
  b.szx=uint8_t(v&7);b.more=(v&8)!=0;b.num=v>>4;return b.num<(1u<<20);
}
struct Uri {bool secure=false;std::string host;uint16_t port=5683;std::vector<std::string> path,query;};
inline bool pctDecode(const std::string &s,std::string &out){
  out.clear();
  for(size_t i=0;i<s.size();i++){
    if(s[i]!='%'){out+=s[i];continue;}
    if(i+2>=s.size())return false;
    int v=0;for(int k=1;k<=2;k++){char c=s[i+k];int h=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;if(h<0)return false;v=v*16+h;}
    out+=char(v);i+=2;
  }
  return true;
}
// rest is "" or "/path[?query]" or "?query"; RFC 7252 §6.4: "/" and "" give no segments, "/a/" gives {"a",""}.
inline bool fillPathQuery(const std::string &rest,Uri &u){
  u.path.clear();u.query.clear();
  if(rest.find('#')!=std::string::npos)return false;
  size_t q=rest.find('?');std::string p=rest.substr(0,q);
  if(!p.empty()){
    if(p[0]!='/')return false;
    if(p.size()>1){size_t i=1;for(;;){size_t e=p.find('/',i);std::string seg;if(!pctDecode(p.substr(i,e==std::string::npos?e:e-i),seg))return false;u.path.push_back(seg);if(e==std::string::npos)break;i=e+1;}}
  }
  if(q!=std::string::npos&&q+1<rest.size()){
    std::string qs=rest.substr(q+1);size_t i=0;
    for(;;){size_t e=qs.find('&',i);std::string seg;if(!pctDecode(qs.substr(i,e==std::string::npos?e:e-i),seg))return false;u.query.push_back(seg);if(e==std::string::npos)break;i=e+1;}
  }
  return true;
}
inline bool parseTarget(const std::string &target,Uri &u){return !target.empty()&&target[0]=='/'&&fillPathQuery(target,u);}
inline bool parseUri(const std::string &s,Uri &u){
  Uri r;size_t p;
  if(s.compare(0,7,"coap://")==0){p=7;}else if(s.compare(0,8,"coaps://")==0){p=8;r.secure=true;r.port=5684;}else return false;
  size_t e=s.find_first_of("/?#",p);if(e==std::string::npos)e=s.size();
  std::string auth=s.substr(p,e-p);
  if(auth.find_first_of("@[]")!=std::string::npos)return false;
  size_t c=auth.find(':');r.host=auth.substr(0,c);if(r.host.empty())return false;
  if(c!=std::string::npos){
    std::string ps=auth.substr(c+1);if(ps.empty()||ps.size()>5)return false;
    uint32_t v=0;for(size_t i=0;i<ps.size();i++){if(ps[i]<'0'||ps[i]>'9')return false;v=v*10+uint32_t(ps[i]-'0');}
    if(v<1||v>65535)return false;
    r.port=uint16_t(v);
  }
  if(!fillPathQuery(s.substr(e),r))return false;
  u.secure=r.secure;u.host=r.host;u.port=r.port;u.path=r.path;u.query=r.query;return true;
}
inline bool isIpv4Literal(const std::string &h){
  int dots=0,digits=0;
  for(size_t i=0;i<h.size();i++){if(h[i]=='.'){if(!digits)return false;dots++;digits=0;}else if(h[i]>='0'&&h[i]<='9')digits++;else return false;}
  return dots==3&&digits>0;
}
inline void applyTarget(Message &m,const Uri &u,bool hostOption){
  if(hostOption&&!isIpv4Literal(u.host))m.add(Opt::UriHost,u.host);
  for(size_t i=0;i<u.path.size();i++)m.add(Opt::UriPath,u.path[i]);
  for(size_t i=0;i<u.query.size();i++)m.add(Opt::UriQuery,u.query[i]);
}
}
