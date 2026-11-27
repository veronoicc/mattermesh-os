// CoAP endpoint: retransmission, dedup, NSTART, block-wise, observe, transport failure.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <deque>
#include "services/coap_endpoint.h"
using namespace coap;
struct FT:Transport {
  std::deque<std::string> in,out;bool dead=false,failSend=false;
  bool send(const uint8_t *d,size_t n) override {if(failSend)return false;out.push_back(std::string((const char*)d,n));return true;}
  int receive(uint8_t *b,size_t cap) override {if(dead)return -1;if(in.empty())return 0;std::string s=in.front();in.pop_front();size_t k=s.size()<cap?s.size():cap;memcpy(b,s.data(),k);return int(k);}
};
static uint32_t s=1;
static uint32_t rng(){return s=s*1103515245u+12345u;}
static void step(Endpoint &ep,uint32_t &now,uint32_t ms){for(uint32_t k=0;k<ms;k+=10){now+=10;ep.poll(now);}}
static Message dec(const std::string &w){Message m;bool ok=decode((const uint8_t*)w.data(),w.size(),m);assert(ok);return m;}
static void push(FT &t,const Message &m){std::string w;bool ok=encode(m,w);assert(ok);t.in.push_back(w);}
static uint16_t nid=0x4000;
static Message mk(Type ty,uint8_t code,const std::string &tok,const std::string &pl){Message m;m.type=ty;m.code=code;m.id=nid++;m.token=tok;m.payload=pl;return m;}
static Message ackFor(const Message &rq,uint8_t code,const std::string &pl){Message m;m.type=Type::Ack;m.code=code;m.id=rq.id;m.token=rq.token;m.payload=pl;return m;}
static Message getReq(const char *path){Message m;m.code=Get;m.add(Opt::UriPath,path);return m;}
static Block blk(uint32_t n,bool more,uint8_t szx){Block b;b.num=n;b.more=more;b.szx=szx;return b;}
static Block blkOf(const Message &m,uint16_t opt){const Option *o=m.find(opt);assert(o);Block b;bool ok=decodeBlock(o->value,b);assert(ok);return b;}
struct Got {int n=0;Result r=Result::Ok;Message m;};
static ResponseHandler rec(Got &g){return [&g](Result r,const Message &m){g.n++;g.r=r;g.m=m;};}
struct ObsRec {std::vector<Result> r;std::vector<bool> reg;std::vector<std::string> pl;};
static ObserveHandler orec(ObsRec &o){return [&o](Result r,const Message &m,bool reg){o.r.push_back(r);o.reg.push_back(reg);o.pl.push_back(m.payload);};}
static std::string src(size_t n){std::string b;for(size_t i=0;i<n;i++)b+=char('a'+i%23);return b;}

int main(){
  // 1 piggybacked
  {FT t;Endpoint ep(t,rng);Got g;uint32_t now=1000;
   assert(ep.request(getReq("a"),true,rec(g),now)>0);assert(t.out.size()==1&&!ep.idle());
   Message rq=dec(t.out.back());assert(rq.type==Type::Con&&rq.code==Get&&rq.token.size()==4&&rq.path()=="/a");
   push(t,ackFor(rq,Content,"hello"));step(ep,now,10);
   assert(g.n==1&&g.r==Result::Ok&&g.m.code==Content&&g.m.payload=="hello"&&ep.idle());}
  // 2 retransmission
  {FT t;Endpoint ep(t,rng);Got g;uint32_t t0=5000,now=t0;
   ep.request(getReq("a"),true,rec(g),now);Message rq=dec(t.out.back());
   uint32_t at[6]={t0};size_t seen=1,tmo=0;
   for(uint32_t k=0;k<200000&&!tmo;k+=10){now+=10;ep.poll(now);while(seen<t.out.size()&&seen<6)at[seen++]=now;if(g.n)tmo=now;}
   assert(t.out.size()==5&&g.n==1&&g.r==Result::Timeout);
   for(size_t i=1;i<5;i++)assert(t.out[i]==t.out[0]);
   uint32_t Tm=at[1]-t0;assert(Tm>=2000&&Tm<=3010);
   for(int k=1;k<=4;k++){int64_t e=int64_t(at[k]-t0)-int64_t((1<<k)-1)*Tm;assert(e>=-160&&e<=10);}
   assert(int64_t(tmo-t0)-int64_t(31*Tm)>=-320&&int64_t(tmo-t0)-int64_t(31*Tm)<=320&&tmo-at[4]>=16*2000u);
   push(t,ackFor(rq,Content,"late"));step(ep,now,100);assert(g.n==1);}
  // 3 separate response
  {FT t;Endpoint ep(t,rng);Got g;uint32_t now=1000;
   ep.request(getReq("a"),true,rec(g),now);Message rq=dec(t.out.back());
   Message e;e.type=Type::Ack;e.id=rq.id;push(t,e);step(ep,now,6000);assert(t.out.size()==1&&g.n==0);
   Message r=mk(Type::Con,Content,rq.token,"ok");push(t,r);step(ep,now,10);
   assert(g.n==1&&g.m.payload=="ok"&&t.out.size()==2);
   Message a=dec(t.out.back());assert(a.type==Type::Ack&&a.code==Empty&&a.id==r.id);std::string first=t.out.back();
   push(t,r);step(ep,now,10);assert(t.out.size()==3&&t.out.back()==first&&g.n==1);
   // 18 dedup expiry
   now+=247001;push(t,r);ep.poll(now);Message x=dec(t.out.back());assert(t.out.size()==4&&x.type==Type::Rst&&x.id==r.id&&g.n==1);}
  // 4 NON
  {FT t;Endpoint ep(t,rng);Got g,h;uint32_t now=1000;
   ep.request(getReq("a"),false,rec(g),now);Message rq=dec(t.out.back());assert(rq.type==Type::Non);
   push(t,mk(Type::Non,Content,rq.token,"n"));step(ep,now,10);assert(g.n==1&&g.r==Result::Ok&&g.m.payload=="n");
   uint32_t t0=now;ep.request(getReq("a"),false,rec(h),now);step(ep,now,59980);assert(h.n==0);step(ep,now,40);assert(h.n==1&&h.r==Result::Timeout&&now-t0>=60000);}
  // 5 RST
  {FT t;Endpoint ep(t,rng);Got g;uint32_t now=1000;
   ep.request(getReq("a"),true,rec(g),now);Message rq=dec(t.out.back());
   Message r;r.type=Type::Rst;r.id=rq.id;push(t,r);step(ep,now,10);assert(g.n==1&&g.r==Result::Reset&&g.m.payload.empty());}
  // 6 unknown token
  {FT t;Endpoint ep(t,rng);uint32_t now=1000;
   Message c=mk(Type::Con,Content,"zzzz","x"),n=mk(Type::Non,Content,"zzzz","x");
   push(t,c);step(ep,now,10);Message a=dec(t.out.back());assert(a.type==Type::Rst&&a.id==c.id);
   push(t,n);step(ep,now,10);a=dec(t.out.back());assert(t.out.size()==2&&a.type==Type::Rst&&a.id==n.id);}
  // 7 peer messages
  {FT t;Endpoint ep(t,rng);uint32_t now=1000;
   Message q=mk(Type::Con,Get,"","");push(t,q);step(ep,now,10);Message a=dec(t.out.back());assert(a.type==Type::Rst&&a.id==q.id);
   Message e=mk(Type::Con,Empty,"","");push(t,e);step(ep,now,10);a=dec(t.out.back());assert(t.out.size()==2&&a.type==Type::Rst&&a.id==e.id);
   push(t,mk(Type::Non,Get,"","")); step(ep,now,10);assert(t.out.size()==2);}
  // 8 garbage
  {FT t;Endpoint ep(t,rng);uint32_t now=1000;
   t.in.push_back(std::string("\x40\x01\xAB\xCD\xF0",5));step(ep,now,10);Message a=dec(t.out.back());assert(t.out.size()==1&&a.type==Type::Rst&&a.id==0xABCD);
   t.in.push_back(std::string("\x50\x01\xAB\xCD\xF0",5));step(ep,now,10);assert(t.out.size()==1);}
  // 9 NSTART
  {FT t;Endpoint ep(t,rng);Got g,h;uint32_t now=1000;
   ep.request(getReq("a"),true,rec(g),now);ep.request(getReq("b"),true,rec(h),now);assert(t.out.size()==1);
   Message r1=dec(t.out.back());push(t,ackFor(r1,Content,"1"));step(ep,now,10);
   assert(g.n==1&&t.out.size()==2);Message r2=dec(t.out.back());assert(r2.path()=="/b");
   push(t,ackFor(r2,Content,"2"));step(ep,now,10);assert(h.n==1&&ep.idle());}
  {FT t;Endpoint ep(t,rng);Got g,h;uint32_t now=1000;
   ep.request(getReq("a"),true,rec(g),now);ep.request(getReq("b"),true,rec(h),now);Message r1=dec(t.out.back());
   Message e;e.type=Type::Ack;e.id=r1.id;push(t,e);step(ep,now,10);assert(t.out.size()==2&&dec(t.out.back()).path()=="/b"&&g.n==0);}
  // 10 ping
  {FT t;Endpoint ep(t,rng);Got g;uint32_t now=1000;
   assert(ep.ping(rec(g),now)>0);assert(t.out.back().size()==4);Message p=dec(t.out.back());assert(p.type==Type::Con&&p.code==Empty);
   Message r;r.type=Type::Rst;r.id=p.id;push(t,r);step(ep,now,10);assert(g.n==1&&g.r==Result::Ok&&ep.idle());}
  // 11 block2
  {std::string body=src(2500);
   for(int bad=0;bad<2;bad++){
    FT t;Endpoint ep(t,rng);Got g;uint32_t now=1000;
    ep.request(getReq("big"),true,rec(g),now);
    size_t off[3]={0,1024,2048},len[3]={1024,1024,452};
    for(int k=0;k<3;k++){
      Message rq=dec(t.out.back());assert(rq.path()=="/big"&&!rq.find(Opt::Observe)&&t.out.size()==size_t(k+1));
      if(k>0){Block b=blkOf(rq,Opt::Block2);assert(b.num==uint32_t(k)&&!b.more&&b.szx==6);}
      Message a=ackFor(rq,Content,body.substr(off[k],len[k]));a.add(Opt::Block2,encodeBlock(blk(uint32_t(k),k<2,6)));
      a.add(Opt::ETag,(bad&&k==1)?"f":"e");push(t,a);step(ep,now,10);
      if(bad&&k==1)break;
    }
    if(bad){assert(g.n==1&&g.r==Result::BadResponse&&ep.idle());}
    else{assert(g.n==1&&g.r==Result::Ok&&g.m.payload==body&&!g.m.find(Opt::Block2)&&ep.idle());}
   }}
  // 12 maxBody
  {std::string body=src(2500);Params p;p.maxBody=2000;FT t;Endpoint ep(t,rng,p);Got g;uint32_t now=1000;
   ep.request(getReq("big"),true,rec(g),now);
   for(int k=0;k<2;k++){Message rq=dec(t.out.back());Message a=ackFor(rq,Content,body.substr(size_t(k)*1024,1024));a.add(Opt::Block2,encodeBlock(blk(uint32_t(k),true,6)));push(t,a);step(ep,now,10);}
   assert(g.n==1&&g.r==Result::TooLarge&&t.out.size()==2&&ep.idle());}
  // 13 block1
  {std::string body=src(3000);
   for(int shrink=0;shrink<2;shrink++){
    FT t;Endpoint ep(t,rng);Got g;uint32_t now=1000;Message q;q.code=Post;q.add(Opt::UriPath,"up");q.payload=body;
    ep.request(q,true,rec(g),now);Message rq=dec(t.out.back());
    Block b=blkOf(rq,Opt::Block1);uint32_t sz;assert(b.num==0&&b.more&&b.szx==6&&rq.payload==body.substr(0,1024)&&rq.uintValue(Opt::Size1,sz)&&sz==3000);
    Message a=ackFor(rq,Continue,"");a.add(Opt::Block1,encodeBlock(blk(0,true,shrink?5:6)));push(t,a);step(ep,now,10);
    rq=dec(t.out.back());b=blkOf(rq,Opt::Block1);
    if(shrink){assert(b.num==2&&b.szx==5&&b.more&&rq.payload==body.substr(1024,512));break;}
    assert(b.num==1&&b.more&&rq.payload==body.substr(1024,1024)&&!rq.find(Opt::Size1));
    a=ackFor(rq,Continue,"");a.add(Opt::Block1,encodeBlock(blk(1,true,6)));push(t,a);step(ep,now,10);
    rq=dec(t.out.back());b=blkOf(rq,Opt::Block1);assert(b.num==2&&!b.more&&b.szx==6&&rq.payload==body.substr(2048));
    a=ackFor(rq,Changed,"done");push(t,a);step(ep,now,10);
    assert(g.n==1&&g.r==Result::Ok&&g.m.code==Changed&&g.m.payload=="done"&&ep.idle());
   }}
  // 14 observe
  {FT t;Endpoint ep(t,rng);ObsRec o;uint32_t now=1000;
   int id=ep.observe(getReq("obs"),orec(o),now);assert(id>0);Message rq=dec(t.out.back());
   const Option *ob=rq.find(Opt::Observe);assert(ob&&ob->value.empty()&&rq.type==Type::Con);
   Message a=ackFor(rq,Content,"v5");a.addUint(Opt::Observe,5);push(t,a);step(ep,now,10);
   assert(o.r.size()==1&&o.r[0]==Result::Ok&&o.reg[0]&&ep.observations()==1);
   const std::string tok=rq.token;
   Message n=mk(Type::Non,Content,tok,"v6");n.addUint(Opt::Observe,6);push(t,n);step(ep,now,10);assert(o.pl.size()==2&&o.pl[1]=="v6");
   n=mk(Type::Non,Content,tok,"v4");n.addUint(Opt::Observe,4);push(t,n);step(ep,now,10);assert(o.pl.size()==2);
   now+=129000;n=mk(Type::Non,Content,tok,"v3");n.addUint(Opt::Observe,3);push(t,n);ep.poll(now);assert(o.pl.size()==3&&o.pl[2]=="v3");
   now+=129000;n=mk(Type::Non,Content,tok,"vmax");n.addUint(Opt::Observe,0xFFFFFF);push(t,n);ep.poll(now);assert(o.pl.size()==4);
   n=mk(Type::Non,Content,tok,"wrap");n.addUint(Opt::Observe,2);push(t,n);ep.poll(now);assert(o.pl.size()==5&&o.pl[4]=="wrap");
   size_t outs=t.out.size();
   n=mk(Type::Con,Content,tok,"con");n.addUint(Opt::Observe,3);push(t,n);ep.poll(now);
   assert(o.pl.size()==6&&t.out.size()==outs+1);Message ak=dec(t.out.back());assert(ak.type==Type::Ack&&ak.code==Empty&&ak.id==n.id);
   n=mk(Type::Non,NotFound,tok,"");push(t,n);ep.poll(now);
   assert(o.pl.size()==7&&o.r[6]==Result::Ok&&!o.reg[6]&&ep.observations()==0&&ep.idle());}
  // 14b observe forces GET; reordered older NON during re-registration is dropped
  {FT t;Endpoint ep(t,rng);ObsRec o;uint32_t now=1000;Message q;q.add(Opt::UriPath,"obs");assert(q.code==0);
   ep.observe(q,orec(o),now);Message rq=dec(t.out.back());assert(rq.code==0x01);
   Message a=ackFor(rq,Content,"v5");a.addUint(Opt::Observe,5);push(t,a);step(ep,now,10);
   step(ep,now,65100);assert(t.out.size()==2);Message rr=dec(t.out.back());assert(rr.token==rq.token);
   size_t n0=o.pl.size();
   Message n=mk(Type::Non,Content,rq.token,"v4");n.addUint(Opt::Observe,4);push(t,n);step(ep,now,10);assert(o.pl.size()==n0);
   n=mk(Type::Non,Content,rq.token,"v6");n.addUint(Opt::Observe,6);push(t,n);step(ep,now,10);assert(o.pl.size()==n0+1&&o.pl.back()=="v6");}
  // 15 cancel
  {FT t;Endpoint ep(t,rng);ObsRec o;uint32_t now=1000;
   int id=ep.observe(getReq("obs"),orec(o),now);Message rq=dec(t.out.back());
   Message a=ackFor(rq,Content,"v");a.addUint(Opt::Observe,5);push(t,a);step(ep,now,10);
   ep.cancel(id,now);Message c=dec(t.out.back());uint32_t v=9;
   assert(t.out.size()==2&&c.type==Type::Con&&c.code==Get&&c.token==rq.token&&c.path()=="/obs"&&c.uintValue(Opt::Observe,v)&&v==1);
   assert(o.r.back()==Result::Cancelled&&!o.reg.back()&&ep.observations()==0);
   size_t n0=o.r.size();Message n=mk(Type::Non,Content,rq.token,"late");n.addUint(Opt::Observe,6);push(t,n);step(ep,now,10);
   Message r=dec(t.out.back());assert(r.type==Type::Rst&&r.id==n.id&&o.r.size()==n0);}
  // 16 re-register
  {FT t;Endpoint ep(t,rng);ObsRec o;uint32_t now=1000;
   ep.observe(getReq("obs"),orec(o),now);Message rq=dec(t.out.back());
   Message a=ackFor(rq,Content,"v");a.addUint(Opt::Observe,5);push(t,a);step(ep,now,10);
   step(ep,now,64900);assert(t.out.size()==1);step(ep,now,150);
   assert(t.out.size()==2);Message g=dec(t.out.back());const Option *ob=g.find(Opt::Observe);assert(g.token==rq.token&&ob&&ob->value.empty()&&g.id!=rq.id&&g.path()=="/obs");}
  // 17 transport death
  {FT t;Endpoint ep(t,rng);Got g;ObsRec o;uint32_t now=1000;
   ep.observe(getReq("obs"),orec(o),now);Message rq=dec(t.out.back());
   Message a=ackFor(rq,Content,"v");a.addUint(Opt::Observe,5);push(t,a);step(ep,now,10);
   ep.request(getReq("a"),true,rec(g),now);t.dead=true;step(ep,now,10);
   assert(g.n==1&&g.r==Result::TransportError&&o.r.back()==Result::TransportError&&!o.reg.back()&&ep.idle());}
  {FT t;Endpoint ep(t,rng);Got g;uint32_t now=1000;t.failSend=true;
   ep.request(getReq("a"),true,rec(g),now);assert(g.n==1&&g.r==Result::TransportError&&ep.idle());}
  printf("PASS: coap endpoint retransmission, dedup, NSTART, block-wise, observe\n");
}
