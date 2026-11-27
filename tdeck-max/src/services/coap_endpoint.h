// CoAP messaging layer (RFC 7252 §4 retransmission/dedup, RFC 7959 block-wise, RFC 7641 observe) over an abstract
// datagram Transport. Pure: no Arduino/FreeRTOS, host-testable. Single peer, single thread: the owner calls poll().
// Handlers run from request()/observe()/cancel()/poll() and may call back into the Endpoint.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <functional>
#include <string>
#include <vector>
#include "services/coap_message.h"
namespace coap {
struct Transport {virtual ~Transport(){} virtual bool send(const uint8_t*,size_t)=0; virtual int receive(uint8_t*,size_t)=0;};
struct Params {
  uint32_t ackTimeoutMs=2000; uint16_t ackRandomPermille=1500; uint8_t maxRetransmit=4;
  uint32_t responseTimeoutMs=60000;
  uint32_t exchangeLifetimeMs=247000, nonLifetimeMs=145000;
  uint8_t blockSzx=6; size_t maxBody=65536, maxDatagram=1152;
  Params(){}
};
enum class Result:uint8_t {Ok,Timeout,Reset,TransportError,TooLarge,BadResponse,Cancelled};
inline const char *resultName(Result r){switch(r){case Result::Ok:return "ok";case Result::Timeout:return "timeout";case Result::Reset:return "reset";case Result::TransportError:return "transport";case Result::TooLarge:return "too-large";case Result::BadResponse:return "bad-response";default:return "cancelled";}}
typedef std::function<void(Result,const Message&)> ResponseHandler;
typedef std::function<void(Result,const Message&,bool registered)> ObserveHandler;
class Endpoint {
public:
  Endpoint(Transport &t,uint32_t (*rng)(),const Params &p=Params()):tp(t),rnd(rng),prm(p){mid=uint16_t(rnd()&0xFFFF);}
  int request(const Message &req,bool confirmable,ResponseHandler done,uint32_t now){
    Exchange x;x.kind=Kind::Req;x.con=confirmable;x.base=req;strip(x.base);x.base.payload.clear();x.payload=req.payload;x.rh=done;
    x.szx1=x.szx2=prm.blockSzx;x.b1=x.payload.size()>(size_t(16)<<prm.blockSzx);
    return add(x,now);
  }
  int observe(const Message &req,ObserveHandler h,uint32_t now){
    Exchange x;x.kind=Kind::Obs;x.base=req;strip(x.base);x.base.payload.clear();x.base.code=Get;x.oh=h;x.szx1=x.szx2=prm.blockSzx;
    return add(x,now);
  }
  int ping(ResponseHandler done,uint32_t now){Exchange x;x.kind=Kind::Ping;x.rh=done;x.id=nextId++;int id=x.id;xs.push_back(x);startQueued(now);return id;}
  void cancel(int id,uint32_t now){
    size_t i=find(id);if(i==xs.size())return;
    Exchange x=xs[i];xs.erase(xs.begin()+i);
    if(x.kind==Kind::Obs&&x.sent){Exchange c;c.kind=Kind::Cancel;c.id=nextId++;c.base=x.base;c.token=x.obsToken;xs.push_back(c);}
    if(x.kind==Kind::Obs){if(x.oh)x.oh(Result::Cancelled,Message(),false);}
    else if(x.kind!=Kind::Cancel&&x.rh)x.rh(Result::Cancelled,Message());
    startQueued(now);
  }
  void poll(uint32_t now){
    uint8_t b[1500];
    for(int n=0;n<16;n++){
      int r=tp.receive(b,sizeof b);
      if(r<0){failAll();return;}
      if(r==0)break;
      onDatagram(b,size_t(r),now);startQueued(now);
    }
    timers(now);startQueued(now);
  }
  bool idle() const {return xs.empty();}
  size_t observations() const {size_t n=0;for(size_t i=0;i<xs.size();i++)if(xs[i].kind==Kind::Obs)n++;return n;}
private:
  enum class Kind:uint8_t {Req,Obs,Ping,Cancel};
  enum class St:uint8_t {Queued,AwaitAck,AwaitResponse,Registered};
  struct Exchange {
    int id=0;Kind kind=Kind::Req;St st=St::Queued;bool con=true,sent=false,fetching=false,b1=false,restarted=false;
    Message base;std::string payload,token,obsToken,wire,body,etag;
    uint16_t mid=0;uint8_t retries=0,szx1=6,szx2=6;uint32_t timeout=0,at=0,nextNum=0,seq=0,seqAt=0,reregAt=0;size_t acked=0;
    ResponseHandler rh;ObserveHandler oh;
  };
  struct Seen {uint16_t mid=0;uint32_t at=0,life=0;std::string wire;};
  Transport &tp;uint32_t (*rnd)();Params prm;uint16_t mid;int nextId=1;
  std::vector<Exchange> xs;std::vector<Seen> seen;

  static bool due(uint32_t now,uint32_t at){return int32_t(now-at)>=0;}
  static void strip(Message &m){m.remove(Opt::Block1);m.remove(Opt::Block2);m.remove(Opt::Size1);m.remove(Opt::Observe);}
  size_t find(int id) const {size_t i=0;while(i<xs.size()&&xs[i].id!=id)i++;return i;}
  bool busy() const {for(size_t i=0;i<xs.size();i++)if(xs[i].st==St::AwaitAck||(xs[i].st==St::AwaitResponse&&!xs[i].con))return true;return false;}
  std::string freshToken(){
    for(;;){
      uint32_t r=rnd();std::string t;for(int i=0;i<4;i++)t+=char(r>>(8*i));
      bool dup=false;for(size_t i=0;i<xs.size();i++)if(xs[i].token==t||xs[i].obsToken==t)dup=true;
      if(!dup)return t;
    }
  }
  // The message an exchange sends next, without type/id/token.
  Message build(const Exchange &x) const {
    Message m;m.code=x.base.code;m.options=x.base.options;
    if(x.kind==Kind::Ping)return m;
    if(x.kind==Kind::Cancel){m.addUint(Opt::Observe,1);return m;}
    if(x.fetching){Block b;b.num=x.nextNum;b.more=false;b.szx=x.szx2;m.add(Opt::Block2,encodeBlock(b));if(!x.b1)m.payload=x.payload;return m;}
    if(x.kind==Kind::Obs){m.addUint(Opt::Observe,0);return m;}
    if(x.b1){
      size_t sz=size_t(16)<<x.szx1;m.payload=x.payload.substr(x.acked,sz);
      Block b;b.num=uint32_t(x.acked/sz);b.more=x.acked+sz<x.payload.size();b.szx=x.szx1;m.add(Opt::Block1,encodeBlock(b));
      if(x.acked==0)m.addUint(Opt::Size1,uint32_t(x.payload.size()));
    } else m.payload=x.payload;
    return m;
  }
  int add(Exchange &x,uint32_t now){
    Message m=build(x);m.token=std::string(4,'t');std::string w;
    if(!encode(m,w)||w.size()>prm.maxDatagram)return -1;
    x.id=nextId++;int id=x.id;xs.push_back(x);startQueued(now);return id;
  }
  void fail(size_t i,Result r){
    Exchange x=xs[i];xs.erase(xs.begin()+i);
    if(x.kind==Kind::Obs){if(x.oh)x.oh(r,Message(),false);}
    else if(x.kind!=Kind::Cancel&&x.rh)x.rh(r,Message());
  }
  void finish(size_t i,const Message &m){ResponseHandler h=xs[i].rh;xs.erase(xs.begin()+i);if(h)h(Result::Ok,m);}
  void failAll(){size_t n=xs.size();for(size_t k=0;k<n&&!xs.empty();k++)fail(0,Result::TransportError);}
  // Starts or restarts an exchange's next message; false when it failed (and was removed).
  bool transmit(size_t i,uint32_t now){
    Exchange &x=xs[i];
    if(x.kind!=Kind::Ping&&x.token.empty()){x.token=freshToken();if(x.kind==Kind::Obs&&x.obsToken.empty())x.obsToken=x.token;}
    Message m=build(x);m.type=x.con?Type::Con:Type::Non;m.id=mid++;m.token=x.token;x.mid=m.id;
    if(!encode(m,x.wire)||x.wire.size()>prm.maxDatagram){fail(i,Result::TooLarge);return false;}
    x.sent=true;
    if(!tp.send((const uint8_t*)x.wire.data(),x.wire.size())){fail(i,Result::TransportError);return false;}
    if(x.con){x.st=St::AwaitAck;x.retries=0;x.timeout=prm.ackTimeoutMs+rnd()%(prm.ackTimeoutMs*(prm.ackRandomPermille-1000u)/1000u+1);x.at=now+x.timeout;}
    else{x.st=St::AwaitResponse;x.at=now+prm.responseTimeoutMs;}
    return true;
  }
  // NSTART=1: only start the next queued exchange when nothing is awaiting an ACK or a NON response.
  void startQueued(uint32_t now){
    for(size_t guard=xs.size()+1;guard>0;guard--){
      if(busy())return;
      size_t i=0;while(i<xs.size()&&xs[i].st!=St::Queued)i++;
      if(i==xs.size())return;
      transmit(i,now);
    }
  }
  static void requeue(Exchange &x){x.st=St::Queued;x.wire.clear();x.token.clear();}
  void timers(uint32_t now){
    for(bool again=true;again;){
      again=false;
      for(size_t i=0;i<xs.size();i++){
        Exchange &x=xs[i];
        if(x.st==St::Registered){if(x.kind==Kind::Obs&&due(now,x.reregAt)){x.st=St::Queued;x.token=x.obsToken;x.wire.clear();}continue;}
        if(x.st==St::Queued||!due(now,x.at))continue;
        if(x.st==St::AwaitResponse||x.retries>=prm.maxRetransmit){fail(i,Result::Timeout);again=true;break;}
        x.retries++;x.timeout*=2;x.at+=x.timeout;
        if(!tp.send((const uint8_t*)x.wire.data(),x.wire.size())){fail(i,Result::TransportError);again=true;break;}
      }
    }
  }
  Seen *findSeen(uint16_t id,uint32_t now){for(size_t i=seen.size();i>0;i--){Seen &s=seen[i-1];if(s.mid==id&&!due(now,s.at+s.life))return &s;}return nullptr;}
  void reply(Type t,uint16_t id){
    Message r;r.type=t;r.id=id;std::string w;encode(r,w);tp.send((const uint8_t*)w.data(),w.size());
    for(size_t i=seen.size();i>0;i--)if(seen[i-1].mid==id){seen[i-1].wire=w;break;}
  }
  void onDatagram(const uint8_t *d,size_t n,uint32_t now){
    Message m;
    if(!decode(d,n,m)){if(n>=4&&(d[0]>>6)==1&&((d[0]>>4)&3)==0)reply(Type::Rst,uint16_t((d[2]<<8)|d[3]));return;}
    if(m.type==Type::Con||m.type==Type::Non){
      Seen *s=findSeen(m.id,now);
      if(s){if(m.type==Type::Con&&!s->wire.empty())tp.send((const uint8_t*)s->wire.data(),s->wire.size());return;}
      if(seen.size()>=32)seen.erase(seen.begin());
      Seen e;e.mid=m.id;e.at=now;e.life=m.type==Type::Con?prm.exchangeLifetimeMs:prm.nonLifetimeMs;seen.push_back(e);
    }
    if(m.type==Type::Ack||m.type==Type::Rst){onAckRst(m,now);return;}
    // Empty CON is a peer ping, a code in class 0 is a request: we are client-only.
    if((m.code>>5)==0){if(m.type==Type::Con)reply(Type::Rst,m.id);return;}
    size_t i=0;bool notif=false;
    for(;i<xs.size();i++){
      const Exchange &x=xs[i];if(x.kind==Kind::Ping||x.kind==Kind::Cancel)continue;
      bool out=x.st==St::AwaitAck||x.st==St::AwaitResponse;
      if(out&&!x.token.empty()&&x.token==m.token)break;
      if(x.kind==Kind::Obs&&!x.obsToken.empty()&&x.obsToken==m.token){notif=true;break;}
    }
    if(i==xs.size()){reply(Type::Rst,m.id);return;}
    if(m.type==Type::Con)reply(Type::Ack,m.id);
    response(i,m,now,notif);
  }
  void onAckRst(Message &m,uint32_t now){
    size_t i=0;while(i<xs.size()&&!(xs[i].st==St::AwaitAck&&xs[i].mid==m.id))i++;
    if(i==xs.size())return;
    Exchange &x=xs[i];
    if(m.type==Type::Rst){
      if(x.kind==Kind::Ping)finish(i,Message());
      else if(x.kind==Kind::Cancel)xs.erase(xs.begin()+i);
      else fail(i,Result::Reset);
      return;
    }
    if(m.code==Empty){
      if(x.kind==Kind::Ping)finish(i,Message());
      else if(x.kind==Kind::Cancel)xs.erase(xs.begin()+i);
      else{x.st=St::AwaitResponse;x.at=now+prm.responseTimeoutMs;}
      return;
    }
    if(x.kind==Kind::Cancel){xs.erase(xs.begin()+i);return;}
    if(x.kind==Kind::Ping||m.token!=x.token)return;
    response(i,m,now,false);
  }
  void response(size_t i,Message &m,uint32_t now,bool notif){
    Exchange &x=xs[i];
    if(x.kind==Kind::Obs){obsResponse(i,m,now,notif);return;}
    if(x.b1&&!x.fetching){
      Block rb;const Option *o=m.find(Opt::Block1);bool hb=o&&decodeBlock(o->value,rb);
      if(m.code==Continue){
        x.acked+=size_t(16)<<x.szx1;
        if(x.acked>=x.payload.size()){fail(i,Result::BadResponse);return;}
        if(hb&&rb.szx<x.szx1)x.szx1=rb.szx;
        requeue(x);return;
      }
      if(m.code==RequestEntityTooLarge&&!x.restarted){
        int ns=hb?int(rb.szx):int(x.szx1)-1;
        if(ns>=0&&ns<int(x.szx1)){x.restarted=true;x.acked=0;x.szx1=uint8_t(ns);requeue(x);return;}
      }
    }
    if(block2(i,m)==1)finish(i,m);
  }
  // 1: m now holds the whole body; 0: next block requeued; -1: exchange failed and removed.
  int block2(size_t i,Message &m){
    Exchange &x=xs[i];
    const Option *o=m.find(Opt::Block2);
    if(!o){if(x.fetching){fail(i,Result::BadResponse);return -1;}m.remove(Opt::Block1);return 1;}
    Block b;
    if(!decodeBlock(o->value,b)||uint64_t(b.num)*b.size()!=x.body.size()){fail(i,Result::BadResponse);return -1;}
    const Option *e=m.find(Opt::ETag);std::string et=e?e->value:std::string();
    if(!x.fetching)x.etag=et;else if(et!=x.etag){fail(i,Result::BadResponse);return -1;}
    x.body+=m.payload;
    if(x.body.size()>prm.maxBody){fail(i,Result::TooLarge);return -1;}
    if(b.more){x.fetching=true;x.nextNum=b.num+1;x.szx2=b.szx;requeue(x);return 0;}
    m.payload=x.body;m.remove(Opt::Block2);m.remove(Opt::Block1);x.body.clear();x.fetching=false;return 1;
  }
  void obsResponse(size_t i,Message &m,uint32_t now,bool notif){
    Exchange &x=xs[i];uint32_t v=0;bool hasObs=m.uintValue(Opt::Observe,v);bool good=(m.code>>5)==2;
    if(!notif&&x.token!=x.obsToken){
      // Reply to a Block2 follow-up of a notification.
      x.st=St::Registered;x.token=x.obsToken;
      if(!good){fail(i,Result::BadResponse);return;}
    } else {
      if(!(good&&hasObs)){ObserveHandler h=x.oh;xs.erase(xs.begin()+i);if(h)h(Result::Ok,m,false);return;}
      v&=0xFFFFFF;
      // A NON/CON arriving during re-registration matches the same token but is still a notification: keep the freshness test.
      if(notif||(m.type!=Type::Ack&&x.seqAt!=0)){
        bool fresh=(x.seq<v&&v-x.seq<(1u<<23))||(x.seq>v&&x.seq-v>(1u<<23))||now-x.seqAt>128000;
        if(!fresh)return;
      }
      // A fresh notification or a registration reply supersedes any half-fetched body and queued re-registration.
      x.st=St::Registered;x.token=x.obsToken;x.fetching=false;x.body.clear();x.wire.clear();
      uint32_t ma=60;m.uintValue(Opt::MaxAge,ma);if(ma>1000000)ma=1000000;
      x.seq=v;x.seqAt=now;x.reregAt=now+ma*1000+5000;
    }
    if(block2(i,m)==1){ObserveHandler h=xs[i].oh;if(h)h(Result::Ok,m,true);}
  }
};
}
