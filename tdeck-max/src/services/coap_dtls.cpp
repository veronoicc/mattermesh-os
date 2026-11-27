#include "services/coap_dtls.h"
#include <stdio.h>
#include <string.h>
#ifndef MM_EMULATOR
#include <mbedtls/ssl.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/pk.h>
#endif
namespace coap {
#ifndef MM_EMULATOR
struct Timer {uint32_t (*clock)()=nullptr;uint32_t t0=0,intMs=0,finMs=0;bool timing=false;};
struct DtlsTransport::State {
 Timer tm;mbedtls_ssl_context ssl;mbedtls_ssl_config conf;mbedtls_x509_crt ca,own;mbedtls_pk_context key;mbedtls_entropy_context entropy;mbedtls_ctr_drbg_context drbg;
 void (*sleep)(uint32_t)=nullptr;bool up=false;
 State(){mbedtls_ssl_init(&ssl);mbedtls_ssl_config_init(&conf);mbedtls_x509_crt_init(&ca);mbedtls_x509_crt_init(&own);mbedtls_pk_init(&key);mbedtls_entropy_init(&entropy);mbedtls_ctr_drbg_init(&drbg);}
 ~State(){mbedtls_ssl_free(&ssl);mbedtls_ssl_config_free(&conf);mbedtls_x509_crt_free(&ca);mbedtls_x509_crt_free(&own);mbedtls_pk_free(&key);mbedtls_ctr_drbg_free(&drbg);mbedtls_entropy_free(&entropy);}
};
static int bioSend(void *ctx,const unsigned char *buf,size_t len){return static_cast<Transport*>(ctx)->send(buf,len)?int(len):MBEDTLS_ERR_SSL_INTERNAL_ERROR;}
static int bioRecv(void *ctx,unsigned char *buf,size_t len){int n=static_cast<Transport*>(ctx)->receive(buf,len);if(n>0)return n;return n==0?MBEDTLS_ERR_SSL_WANT_READ:MBEDTLS_ERR_SSL_INTERNAL_ERROR;}
#else
struct DtlsTransport::State {};
#endif
DtlsTransport::DtlsTransport(Transport &inner):s(new State),inner(inner){}
DtlsTransport::~DtlsTransport(){
#ifndef MM_EMULATOR
 if(s->up)mbedtls_ssl_close_notify(&s->ssl);
#endif
}
#ifdef MM_EMULATOR
bool DtlsTransport::handshake(const DtlsConfig&,std::string &why){why="DTLS is not available in the emulator";return false;}
bool DtlsTransport::send(const uint8_t*,size_t){return false;}
int DtlsTransport::receive(uint8_t*,size_t){return -1;}
#else
// mbedTLS get_delay semantics: -1 cancelled, 2 final delay passed, 1 intermediate passed, 0 neither.
static void timerSetCb(void *ctx,uint32_t intMs,uint32_t finMs){auto *t=static_cast<Timer*>(ctx);t->intMs=intMs;t->finMs=finMs;t->timing=finMs!=0;if(finMs)t->t0=t->clock();}
static int timerGetCb(void *ctx){auto *t=static_cast<Timer*>(ctx);if(!t->timing)return -1;uint32_t el=t->clock()-t->t0;return el>=t->finMs?2:el>=t->intMs?1:0;}
bool DtlsTransport::handshake(const DtlsConfig &c,std::string &why){
 if(!c.clockMs||!c.sleepMs){why="DTLS needs a clock";return false;}
 bool psk=!c.pskIdentity.empty();if(!psk&&!c.caPem){why="coaps needs a PSK or a CA certificate";return false;}
 State &t=*s;t.tm.clock=c.clockMs;t.sleep=c.sleepMs;
 static const int pskSuites[]={MBEDTLS_TLS_PSK_WITH_AES_128_CCM_8,MBEDTLS_TLS_PSK_WITH_AES_128_GCM_SHA256,MBEDTLS_TLS_PSK_WITH_AES_128_CBC_SHA256,0};
 static const int certSuites[]={MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_CCM_8,MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,0};
 int rc=mbedtls_ctr_drbg_seed(&t.drbg,mbedtls_entropy_func,&t.entropy,reinterpret_cast<const unsigned char*>("mm-dtls"),7);
 if(!rc)rc=mbedtls_ssl_config_defaults(&t.conf,MBEDTLS_SSL_IS_CLIENT,MBEDTLS_SSL_TRANSPORT_DATAGRAM,MBEDTLS_SSL_PRESET_DEFAULT);
 if(rc){why="DTLS setup failed";return false;}
 mbedtls_ssl_conf_rng(&t.conf,mbedtls_ctr_drbg_random,&t.drbg);mbedtls_ssl_conf_handshake_timeout(&t.conf,2000,32000);
 if(psk){
  if(mbedtls_ssl_conf_psk(&t.conf,reinterpret_cast<const unsigned char*>(c.psk.data()),c.psk.size(),reinterpret_cast<const unsigned char*>(c.pskIdentity.data()),c.pskIdentity.size())){why="DTLS bad PSK";return false;}
  mbedtls_ssl_conf_ciphersuites(&t.conf,pskSuites);mbedtls_ssl_conf_authmode(&t.conf,MBEDTLS_SSL_VERIFY_NONE);
 }else{
  if(mbedtls_x509_crt_parse(&t.ca,reinterpret_cast<const unsigned char*>(c.caPem),strlen(c.caPem)+1)<0){why="DTLS bad CA certificate";return false;}
  mbedtls_ssl_conf_ca_chain(&t.conf,&t.ca,nullptr);mbedtls_ssl_conf_authmode(&t.conf,MBEDTLS_SSL_VERIFY_REQUIRED);
  if(c.certPem&&c.keyPem){
   if(mbedtls_x509_crt_parse(&t.own,reinterpret_cast<const unsigned char*>(c.certPem),strlen(c.certPem)+1)<0||mbedtls_pk_parse_key(&t.key,reinterpret_cast<const unsigned char*>(c.keyPem),strlen(c.keyPem)+1,nullptr,0)||mbedtls_ssl_conf_own_cert(&t.conf,&t.own,&t.key)){why="DTLS bad client certificate";return false;}
  }
  mbedtls_ssl_conf_ciphersuites(&t.conf,certSuites);
 }
 if(mbedtls_ssl_setup(&t.ssl,&t.conf)){why="DTLS setup failed";return false;}
 mbedtls_ssl_set_mtu(&t.ssl,1400);
 if(!c.hostname.empty()&&mbedtls_ssl_set_hostname(&t.ssl,c.hostname.c_str())){why="DTLS bad hostname";return false;}
 mbedtls_ssl_set_bio(&t.ssl,&inner,bioSend,bioRecv,nullptr);mbedtls_ssl_set_timer_cb(&t.ssl,&t.tm,timerSetCb,timerGetCb);
 uint32_t t0=c.clockMs();
 while((rc=mbedtls_ssl_handshake(&t.ssl))!=0){
  if(rc!=MBEDTLS_ERR_SSL_WANT_READ&&rc!=MBEDTLS_ERR_SSL_WANT_WRITE){char b[48];snprintf(b,sizeof b,"DTLS handshake failed (-0x%04X)",unsigned(-rc));why=b;return false;}
  if(uint32_t(c.clockMs()-t0)>=c.handshakeTimeoutMs){why="DTLS handshake timeout";return false;}
  c.sleepMs(10);
 }
 t.up=true;return true;}
bool DtlsTransport::send(const uint8_t *data,size_t n){
 if(!s->up)return false;
 for(int i=0;i<4;i++){int rc=mbedtls_ssl_write(&s->ssl,data,n);if(rc>0)return size_t(rc)==n;if(rc!=MBEDTLS_ERR_SSL_WANT_READ&&rc!=MBEDTLS_ERR_SSL_WANT_WRITE)return false;if(i<3)s->sleep(5);}
 return false;}
int DtlsTransport::receive(uint8_t *out,size_t cap){
 if(!s->up)return -1;
 int rc=mbedtls_ssl_read(&s->ssl,out,cap);if(rc>0)return rc;
 return(rc==MBEDTLS_ERR_SSL_WANT_READ||rc==MBEDTLS_ERR_SSL_WANT_WRITE||rc==MBEDTLS_ERR_SSL_TIMEOUT)?0:-1;}
#endif
}
