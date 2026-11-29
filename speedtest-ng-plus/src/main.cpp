// SPDX-License-Identifier: GPL-3.0-only
#include <curl/curl.h>
#include <json-c/json.h>
#include <algorithm>
#include <array>
#include "vpn-adaptive.h"
#include <map>
#include <memory>
#include <cstdint>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <cctype>
#include <stdexcept>
#include <string>
#include <vector>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <arpa/inet.h>
using Clock=std::chrono::steady_clock;
using namespace std;
static string dir, history, mode, backend, base, proxy, auth, direct_proxy;
static json_object *state=nullptr;
static CURL *connection=nullptr;
static string stage;
static bool automatic_selection=false;
static bool download_started=false;
static Clock::time_point last, phase_start;
static curl_off_t phase_bytes=0;
static constexpr double measurement_seconds=10.0;
static constexpr int download_chunks=16, upload_chunks=40, upload_streams=4;
static constexpr int direct_download_streams=4, vpn_download_streams=6, vpn_upload_streams=4;
// VPN-only design adapted from Ketok4321/speedtest (GPL-3.0).
static map<string,array<string,4>> vpn_catalog_urls;
static constexpr curl_off_t upload_chunk_bytes=16000000, min_upload_chunk=1000000, upload_budget=640000000;
static double elapsed(Clock::time_point t){return chrono::duration<double>(Clock::now()-t).count();}
static void put(json_object *o,const char *k,const string &v){json_object_object_add(o,k,json_object_new_string(v.c_str()));}
static void num(json_object *o,const char *k,double v){json_object_object_add(o,k,json_object_new_double(v));}
static void save(const string &path,json_object *o){string tmp=path+".new"; if(json_object_to_file_ext(tmp.c_str(),o,JSON_C_TO_STRING_PLAIN)!=0)throw runtime_error("Cannot write state"); if(rename(tmp.c_str(),path.c_str())) {unlink(tmp.c_str());throw runtime_error("Cannot replace state");}}
static void publish(){save(dir+"/status.json",state);}
struct RateLimited : runtime_error { using runtime_error::runtime_error; };
// The same operator's endpoints share a cooldown across DIRECT and VPN.
static string cooldown_key(const string &url){
 const auto end=url.find('/',8);
 string host=url.substr(8,end==string::npos?string::npos:end-8);
 transform(host.begin(),host.end(),host.begin(),[](unsigned char ch){return static_cast<char>(tolower(ch));});
 if(host=="st-mc.prits.ru")return "prits";
 if(host=="speedtest.galsnet.ru")return "galsnet";
 if(host=="www.librespeed.fi")return "helsinki";
 if(host=="speed.fs-it.systems")return "fsit";
 if(host=="st-be-rm2.infra.garr.it")return "garr";
 if(host=="speedtest1.sox.rs")return "sox";
 if(host=="speed1.e-caps.net")return "ecaps";
 if(host=="argalasti.skoultsos.eu")return "cosmote";
 if(host=="librespeed-dtw.rackgenius.com")return "rackgenius";
 if(host=="mispeed.rackgenius.com")return "rackgenius";
 if(host=="librespeed.a573.net")return "a573";
 if(host=="speed.cloudflare.com")return "cloudflare";
 if(host=="fast.kabi.tk")return "kabi";
 if(host=="finew.openspeed.org")return "dhig";
 if(host=="speedtest.kamilszczepanski.com")return "inea";
 if(host=="speedtest.cesnet.cz")return "cesnet";
 if(host=="librespeed.turris.cz")return "turris";
 if(host=="spd-rudp.hostkey.ru")return "hostkey";
 if(host=="speedtest.59telecom.ru")return "59telecom";
 if(host=="test.ppcom.ru")return "ppcom";
 if(host=="speedtest.intercon.ru")return "intercon";
 auto suffix=[&](const string &s){return host.size()>s.size()&&host.compare(host.size()-s.size(),s.size(),s)==0;};
 if(suffix(".speedtest.clouvider.net"))return "clouvider";
 if(suffix(".sharktech.net"))return "sharktech";
 if(suffix(".backend.librespeed.org"))return "librespeed";
 if(vpn_catalog_urls.count(url))return "catalog-"+host;
 return "custom";
}
static string libre_url(const string &file){
 if(mode=="vpn"){
  auto it=vpn_catalog_urls.find(base);
  if(it!=vpn_catalog_urls.end()){
   if(file=="garbage")return it->second[0];
   if(file=="getIP")return it->second[3];
   if(file=="ping")return it->second[2];
   if(file=="empty")return it->second[1];
  }
  if(file=="ping")return base+"/empty"+((cooldown_key(base)=="hostkey"||cooldown_key(base)=="59telecom")?"":".php");
 }
 const auto key=cooldown_key(base);
 return base+"/"+file+((key=="hostkey"||key=="59telecom")?"":".php");
}
static long long remaining_file(const string &name){
 long long until=0;ifstream f(dir+"/"+name);f>>until;
 const auto now=static_cast<long long>(time(nullptr));
 return until>now?until-now:0;
}
static long long cooldown_remaining(){
 return (backend=="auto"||backend=="auto-direct"||backend=="auto-vpn"||backend=="iperf3")?0LL:remaining_file("cooldown-"+cooldown_key(base));
}
static void check_cooldown(){
 const auto left=cooldown_remaining();
 if(left>0)throw RateLimited("HTTP 429: server rate limit; retry after "+to_string(left)+" seconds");
}
static void save_cooldown(const string &key,long long until){
 const string path=dir+"/cooldown-"+key,tmp=path+".new";
 {ofstream f(tmp);f<<until<<"\n";f.close();if(!f)throw RateLimited("HTTP 429: rate limit; unable to save cooldown");}
 if(rename(tmp.c_str(),path.c_str())!=0)throw RateLimited("HTTP 429: rate limit; unable to save cooldown");
}
static void check_rate_limit(CURL *h,long code){
 if(code!=429)return;
 curl_off_t retry=0;curl_easy_getinfo(h,CURLINFO_RETRY_AFTER,&retry);
 const auto now=static_cast<long long>(time(nullptr));
 const long long delay=max(120LL,static_cast<long long>(retry));
 const long long until=now+min(delay,numeric_limits<long long>::max()-now);
 save_cooldown(cooldown_key(base),until);
 throw RateLimited("HTTP 429: server rate limit; retry after "+to_string(delay)+" seconds");
}
static bool cancelled(){return access((dir+"/cancel").c_str(),F_OK)==0;}
static void phase(const string &s){phase_start=Clock::now();phase_bytes=0;stage=s;put(state,"stage",s);num(state,"live_mbit",0);publish();}
static string stamp(){time_t t=time(nullptr);char b[32];tm m{};gmtime_r(&t,&m);strftime(b,sizeof b,"%Y-%m-%dT%H:%M:%SZ",&m);return b;}
struct Transfer {Clock::time_point start=Clock::now(); bool capture=false, measure=false, upload=false; size_t received=0; string body; curl_off_t remaining=0; uint64_t random_state=0;};
static size_t write_cb(char *p,size_t s,size_t n,void *u){auto *t=static_cast<Transfer*>(u);size_t z=s*n;t->received+=z;if(t->measure&&!t->upload&&t->received>=65536)download_started=true;if(t->received>(mode=="vpn"&&t->measure&&!t->upload?100ULL:64ULL)*1024*1024)return 0;if(t->capture){if(t->body.size()+z>65536)return 0;t->body.append(p,z);}return z;}
static size_t read_cb(char *p,size_t s,size_t n,void *u){auto *t=static_cast<Transfer*>(u);size_t z=static_cast<size_t>(min<curl_off_t>(s*n,t->remaining));if(mode=="vpn"&&t->upload){
 if(!t->random_state)t->random_state=static_cast<uint64_t>(Clock::now().time_since_epoch().count())^static_cast<uint64_t>(reinterpret_cast<uintptr_t>(t));
 if(!t->random_state)t->random_state=1;
 size_t off=0;
 while(off<z){
  uint64_t x=t->random_state;x^=x>>12;x^=x<<25;x^=x>>27;t->random_state=x;
  const uint64_t word=x*UINT64_C(2685821657736338717);
  const size_t count=min(sizeof word,z-off);memcpy(p+off,&word,count);off+=count;
 }
 }else memset(p,'x',z);t->remaining-=z;return z;}
static int progress(void *u,curl_off_t,curl_off_t down,curl_off_t,curl_off_t up){auto *t=static_cast<Transfer*>(u);if(cancelled())return 1;if(t->measure&&elapsed(last)>=0.15){double sec=elapsed(phase_start);num(state,"live_mbit",sec>0?double(phase_bytes+(t->upload?up:down))*8/sec/1e6:0);try{publish();}catch(...){return 1;}last=Clock::now();}return 0;}
struct Response {string body; double ms=0, mbit=0; curl_off_t bytes=0; bool window_end=false;};
static string curl_error(CURLcode rc,const char *detail){return string(curl_easy_strerror(rc))+" (curl "+to_string(static_cast<int>(rc))+")"+(detail[0]?string(": ")+detail:"");}
static void configure_request(CURL *h,Transfer &t,const string &url,curl_off_t upload,bool measure,char *detail){
 curl_easy_reset(h);
 curl_easy_setopt(h,CURLOPT_ERRORBUFFER,detail);curl_easy_setopt(h,CURLOPT_URL,url.c_str());curl_easy_setopt(h,CURLOPT_PROTOCOLS_STR,"https");curl_easy_setopt(h,CURLOPT_FOLLOWLOCATION,0L);curl_easy_setopt(h,CURLOPT_CONNECTTIMEOUT,automatic_selection?3L:(measure?8L:4L));curl_easy_setopt(h,CURLOPT_TIMEOUT,measure?(automatic_selection?20L:40L):6L);curl_easy_setopt(h,CURLOPT_NOSIGNAL,1L);curl_easy_setopt(h,CURLOPT_LOW_SPEED_LIMIT,1L);curl_easy_setopt(h,CURLOPT_LOW_SPEED_TIME,10L);curl_easy_setopt(h,CURLOPT_SSL_VERIFYPEER,1L);curl_easy_setopt(h,CURLOPT_SSL_VERIFYHOST,2L);curl_easy_setopt(h,CURLOPT_USERAGENT,"Speedtest-NG-Plus/0.1");curl_easy_setopt(h,CURLOPT_HTTP_VERSION,CURL_HTTP_VERSION_1_1);curl_easy_setopt(h,CURLOPT_WRITEFUNCTION,write_cb);curl_easy_setopt(h,CURLOPT_WRITEDATA,&t);curl_easy_setopt(h,CURLOPT_NOPROGRESS,0L);curl_easy_setopt(h,CURLOPT_XFERINFOFUNCTION,progress);curl_easy_setopt(h,CURLOPT_XFERINFODATA,&t);curl_easy_setopt(h,CURLOPT_BUFFERSIZE,65536L);curl_easy_setopt(h,CURLOPT_UPLOAD_BUFFERSIZE,65536L);
 if(mode=="vpn")curl_easy_setopt(h,CURLOPT_ACCEPT_ENCODING,"identity");
 if(const char *ca=getenv("SSL_CERT_FILE"))curl_easy_setopt(h,CURLOPT_CAINFO,ca);
 if(mode=="vpn"||!direct_proxy.empty()){curl_easy_setopt(h,CURLOPT_PROXY,(mode=="vpn"?proxy:direct_proxy).c_str());curl_easy_setopt(h,CURLOPT_PROXYTYPE,CURLPROXY_SOCKS5_HOSTNAME);curl_easy_setopt(h,CURLOPT_NOPROXY,"");if(mode=="vpn"&&!auth.empty())curl_easy_setopt(h,CURLOPT_PROXYUSERPWD,auth.c_str());}else{curl_easy_setopt(h,CURLOPT_PROXY,"");curl_easy_setopt(h,CURLOPT_NOPROXY,"*");}
 if(upload){curl_easy_setopt(h,CURLOPT_POST,1L);curl_easy_setopt(h,CURLOPT_POSTFIELDSIZE_LARGE,upload);curl_easy_setopt(h,CURLOPT_READFUNCTION,read_cb);curl_easy_setopt(h,CURLOPT_READDATA,&t);}
}
static Response request(const string &url,bool capture=false,curl_off_t upload=0,bool measure=false,long timeout_ms=0){
 if(cancelled())throw runtime_error("Cancelled");
 check_cooldown();
 if(!connection)throw runtime_error("curl init failed");
 Transfer t;t.capture=capture;t.measure=measure;t.upload=upload>0;t.remaining=upload;
 auto h=connection;char detail[CURL_ERROR_SIZE]={};configure_request(h,t,url,upload,measure,detail);
 const bool timed=measure&&!upload&&mode=="vpn";
 if(timed)timeout_ms=max(1L,static_cast<long>(ceil((measurement_seconds-elapsed(phase_start))*1000)));
 if(timeout_ms>0){curl_easy_setopt(h,CURLOPT_TIMEOUT_MS,timeout_ms);curl_easy_setopt(h,CURLOPT_CONNECTTIMEOUT_MS,min(3000L,timeout_ms));}
 t.start=Clock::now();last=t.start;
 CURLcode rc=curl_easy_perform(h);long code=0;curl_easy_getinfo(h,CURLINFO_RESPONSE_CODE,&code);check_rate_limit(h,code);
 if(cancelled())throw runtime_error("Cancelled");
 double seconds=0,ttfb=0;curl_easy_getinfo(h,CURLINFO_TOTAL_TIME,&seconds);curl_easy_getinfo(h,CURLINFO_STARTTRANSFER_TIME,&ttfb);
 curl_off_t bytes=0;curl_easy_getinfo(h,upload?CURLINFO_SIZE_UPLOAD_T:CURLINFO_SIZE_DOWNLOAD_T,&bytes);
 const bool good_http=code>=200&&code<300;
 const bool window_end=timed&&rc==CURLE_OPERATION_TIMEDOUT&&elapsed(phase_start)>=measurement_seconds-0.02&&((good_http&&(bytes>0||phase_bytes>0))||(code==0&&bytes==0&&phase_bytes>0));
 if(rc!=CURLE_OK&&!window_end)throw runtime_error(string(stage)+": "+curl_error(rc,detail));
 if(!window_end&&!good_http)throw runtime_error("HTTP "+to_string(code));
 if(upload&&bytes!=upload)throw runtime_error("Incomplete upload");
 Response r;r.body=move(t.body);r.ms=ttfb*1000;r.bytes=bytes;r.window_end=window_end;r.mbit=seconds>0?double(bytes)*8/seconds/1e6:0;return r;
}
static string bust(const string &u){return u+(u.find('?')==string::npos?"?":"&")+"r="+to_string(Clock::now().time_since_epoch().count());}
static string value_line(const string &s,const string &key){size_t p=0;while(p<s.size()){auto e=s.find('\n',p);if(e==string::npos)e=s.size();if(s.compare(p,key.size(),key)==0)return s.substr(p+key.size(),e-p-key.size());p=e+1;}return "";}
static double median(vector<double> v){sort(v.begin(),v.end());return v.size()%2?v[v.size()/2]:(v[v.size()/2-1]+v[v.size()/2])/2;}
static double jitter(const vector<double>&v){double n=0;for(size_t i=1;i<v.size();++i)n+=abs(v[i]-v[i-1]);return v.size()>1?n/(v.size()-1):0;}
static void record(){json_object *a=json_object_from_file(history.c_str());if(!a||!json_object_is_type(a,json_type_array)){if(a)json_object_put(a);a=json_object_new_array();}while(json_object_array_length(a)>=50)json_object_array_del_idx(a,0,1);json_object_array_add(a,json_object_get(state));try{save(history,a);}catch(...){json_object_put(a);throw;}json_object_put(a);}
static string exit_ip(){string ip;
 if(backend=="cloudflare"){auto r=request(base+"/cdn-cgi/trace",true);ip=value_line(r.body,"ip=");put(state,"location",value_line(r.body,"colo="));}else{auto r=request(bust(libre_url("getIP")),true);auto *j=json_tokener_parse(r.body.c_str());json_object *v=nullptr;if(j&&json_object_object_get_ex(j,"processedString",&v))ip=json_object_get_string(v);if(j)json_object_put(j);if(ip.empty())ip=r.body;auto sep=ip.find(" - ");if(sep!=string::npos)ip.resize(sep);}
 while(!ip.empty()&&(ip.back()=='\n'||ip.back()=='\r'||ip.back()==' '))ip.pop_back();
 unsigned char addr[16];char normalized[INET6_ADDRSTRLEN];int family=inet_pton(AF_INET,ip.c_str(),addr)==1?AF_INET:inet_pton(AF_INET6,ip.c_str(),addr)==1?AF_INET6:0;
 if(!family||!inet_ntop(family,addr,normalized,sizeof normalized))throw runtime_error("Exit IP unavailable; route not confirmed");
 return normalized;
}

// Concurrent HTTP/1.1 transfers in one event loop (no additional worker threads).
struct TransferSlot {
 CURL *easy=nullptr; Transfer transfer; char error[CURL_ERROR_SIZE]={}; bool active=false; curl_off_t payload=0; double retry_after=0;
};
struct TransferPool {
 CURLM *multi=curl_multi_init();
 curl_slist *headers=nullptr;
 vector<TransferSlot> slots;
 explicit TransferPool(int streams):slots(static_cast<size_t>(streams)){}
 ~TransferPool(){
  for(auto &s:slots)if(s.easy){if(s.active&&multi)curl_multi_remove_handle(multi,s.easy);curl_easy_cleanup(s.easy);}
  if(multi)curl_multi_cleanup(multi);
  curl_slist_free_all(headers);
 }
};
static void multi_check(CURLMcode rc){if(rc!=CURLM_OK)throw runtime_error(string("Transfer event loop: ")+curl_multi_strerror(rc));}
static void measure_parallel(const string &url,bool upload){
 check_cooldown();
 const bool vpn=mode=="vpn", timed_download=vpn&&!upload;
 const int streams=upload?(vpn?vpn_upload_streams:upload_streams):(vpn?vpn_download_streams:direct_download_streams);
 const int max_chunks=upload?upload_chunks:(timed_download?(backend=="librespeed"?8:16):((automatic_selection&&backend=="librespeed")?32:download_chunks));
 phase(upload?"upload":"download");
 num(state,"target_seconds",measurement_seconds);
 num(state,upload?"upload_streams":"download_streams",streams);
 TransferPool pool(streams);
 if(!pool.multi)throw runtime_error("Transfer multi init failed");
 if(upload){
  pool.headers=curl_slist_append(nullptr,"Expect: 100-continue");
  if(!pool.headers)throw runtime_error("Upload header allocation failed");
 }
 multi_check(curl_multi_setopt(pool.multi,CURLMOPT_MAX_TOTAL_CONNECTIONS,long(streams)));
 int launched=0,active=0,completed=0,transport_errors=0;
 VpnAdaptive adaptive(streams);
 double last_new_launch=-1.0, launch_until=measurement_seconds;
 const double upload_hard_deadline=22.0;
 string last_transport_error;
 const bool tune_vpn=upload&&mode=="vpn";
 const curl_off_t initial_payload=upload&&cooldown_key(base)=="59telecom"?4000000:tune_vpn?4000000:upload_chunk_bytes;
 curl_off_t next_payload=initial_payload, payload_ceiling=upload&&cooldown_key(base)=="59telecom"?4000000:upload_chunk_bytes;
 if(upload)num(state,"upload_initial_chunk_bytes",initial_payload);
 curl_off_t reserved=0,client_sent=0,client_rejected=0;
 auto can_launch=[&](){return upload?reserved+next_payload<=upload_budget&&(!vpn||launched<upload_chunks*2):launched<max_chunks;};
 auto stream_failure=[&](){
  if(!vpn)return;
  const double now=elapsed(phase_start);adaptive.failure(now);
  if(upload&&completed==0){next_payload=max(min_upload_chunk,next_payload/2);launch_until=18.0;}
 };
 auto launch=[&](TransferSlot &s){
  const bool new_slot=!s.easy;
  if(new_slot)s.easy=curl_easy_init();
  if(!s.easy)throw runtime_error("Transfer init failed");
  s.payload=upload?next_payload:0;
  reserved+=s.payload;
  s.transfer=Transfer{};s.transfer.measure=!upload;s.transfer.upload=upload;s.transfer.remaining=s.payload;
  memset(s.error,0,sizeof s.error);
  configure_request(s.easy,s.transfer,bust(url)+"&stream="+to_string(launched),s.payload,true,s.error);
  curl_easy_setopt(s.easy,CURLOPT_NOPROGRESS,1L);
  if(vpn)curl_easy_setopt(s.easy,CURLOPT_CONNECTTIMEOUT_MS,8000L);
  if(tune_vpn){const long ms=max(1L,static_cast<long>((upload_hard_deadline-elapsed(phase_start))*1000));curl_easy_setopt(s.easy,CURLOPT_TIMEOUT_MS,min(12000L,ms));curl_easy_setopt(s.easy,CURLOPT_CONNECTTIMEOUT_MS,min(8000L,ms));}
  if(timed_download){const long ms=max(1L,static_cast<long>(ceil((measurement_seconds-elapsed(phase_start))*1000)));curl_easy_setopt(s.easy,CURLOPT_TIMEOUT_MS,ms);curl_easy_setopt(s.easy,CURLOPT_CONNECTTIMEOUT_MS,min(8000L,ms));}
  if(upload){
   curl_easy_setopt(s.easy,CURLOPT_HTTPHEADER,pool.headers);
   curl_easy_setopt(s.easy,CURLOPT_EXPECT_100_TIMEOUT_MS,250L);
  }
  // Keep the established DIRECT upload path untouched; tune only new parallel paths.
  if(!upload&&!vpn)curl_easy_setopt(s.easy,CURLOPT_BUFFERSIZE,262144L);
  s.transfer.start=Clock::now();
  multi_check(curl_multi_add_handle(pool.multi,s.easy));
  s.active=true;++active;++launched;
  if(vpn){if(new_slot)last_new_launch=elapsed(phase_start);adaptive.launched(active);}
 };
 auto fill=[&](){
  if(elapsed(phase_start)>=launch_until)return;
  for(size_t i=0;i<pool.slots.size();++i){
   auto &slot=pool.slots[i];
   if(vpn&&active>=adaptive.limit)break;
   if(slot.active||!can_launch())continue;
   if(vpn&&(elapsed(phase_start)<slot.retry_after||(!slot.easy&&elapsed(phase_start)-last_new_launch<0.3)))continue;
   launch(slot);
  }
 };
 fill();
 last=Clock::now();
 while(active>0||(vpn&&can_launch()&&elapsed(phase_start)<launch_until)){
  if(cancelled())throw runtime_error("Cancelled");
  if(active==0){fill();if(active==0){usleep(20000);continue;}}
  if(cancelled())throw runtime_error("Cancelled");
  int running=0;multi_check(curl_multi_perform(pool.multi,&running));
  int queued=0;
  while(auto *msg=curl_multi_info_read(pool.multi,&queued)){
   if(msg->msg!=CURLMSG_DONE)continue;
   for(auto &s:pool.slots)if(s.active&&s.easy==msg->easy_handle){
    auto result=msg->data.result;long code=0;curl_off_t bytes=0;
    curl_easy_getinfo(s.easy,CURLINFO_RESPONSE_CODE,&code);
    check_rate_limit(s.easy,code);
    curl_easy_getinfo(s.easy,upload?CURLINFO_SIZE_UPLOAD_T:CURLINFO_SIZE_DOWNLOAD_T,&bytes);
    if(tune_vpn){
     const auto sent=max(curl_off_t(0),min(bytes,s.payload));
     client_sent+=sent;
     if(code>=300)client_rejected+=sent;
    }
    multi_check(curl_multi_remove_handle(pool.multi,s.easy));s.active=false;--active;
    // Some peers close before libcurl receives the HTTP error. Only an early
    // send/receive failure with no final HTTP response is eligible for a smaller retry.
    const bool early_close=code<200&&bytes<s.payload&&
     (result==CURLE_SEND_ERROR||result==CURLE_RECV_ERROR||result==CURLE_GOT_NOTHING);
    if(upload&&(code==413||early_close)&&s.payload>min_upload_chunk){
     const auto smaller=max(min_upload_chunk,s.payload/2);
     payload_ceiling=min(payload_ceiling,smaller);
     if(smaller<next_payload){
      next_payload=smaller;
      cerr<<stamp()<<" ["<<mode<<"/upload] "<<base<<(code==413?": HTTP 413":": early connection close")<<"; reducing POST to "<<next_payload<<" bytes\n";
     }
     // Rejected bytes never count as successful throughput. Keep this phase and its clock.
     if(vpn){
      s.retry_after=elapsed(phase_start)+0.25;
      if(early_close){++transport_errors;last_transport_error=stage+": "+curl_error(result,s.error);stream_failure();}
      else adaptive.failure(elapsed(phase_start));
     }
     break;
    }
    if(upload&&code==413)throw runtime_error("upload HTTP 413 at minimum POST size");
    if(timed_download&&result==CURLE_OPERATION_TIMEDOUT&&elapsed(phase_start)>=measurement_seconds-0.02){
     if(code>=200&&code<300){phase_bytes+=bytes;num(state,"download_window_limited",1);}
     else if(code!=0)throw runtime_error(stage+" HTTP "+to_string(code));
     else {++transport_errors;last_transport_error=stage+": "+curl_error(result,s.error);}
     break;
    }
    // An independent VPN stream can fail without invalidating the others.
    // Do not suppress HTTP errors, TLS verification, proxy auth or 429.
    if(vpn&&code<300&&
       (result==CURLE_OPERATION_TIMEDOUT||result==CURLE_COULDNT_CONNECT||
        result==CURLE_SEND_ERROR||result==CURLE_RECV_ERROR||result==CURLE_GOT_NOTHING||
        result==CURLE_PARTIAL_FILE)){
     ++transport_errors;
     last_transport_error=stage+": "+curl_error(result,s.error);
     cerr<<stamp()<<" ["<<mode<<"/"<<stage<<"] stream failed: "<<last_transport_error<<'\n';
     s.retry_after=elapsed(phase_start)+0.25;
     stream_failure();
     if(upload&&result==CURLE_OPERATION_TIMEDOUT&&completed>0)next_payload=max(min_upload_chunk,next_payload/2);
     // An interrupted POST is never credited, nor is an aborted GET
     // except at the deliberately configured download deadline above.
     break;
    }
    if(result!=CURLE_OK)throw runtime_error(stage+": "+curl_error(result,s.error));
    if(code<200||code>=300)throw runtime_error(stage+" HTTP "+to_string(code));
    if(upload&&bytes!=s.payload)throw runtime_error("Incomplete upload");
    if(!upload&&(bytes<1000000||(backend=="cloudflare"&&bytes!=50000000)))throw runtime_error("Incomplete download");
    phase_bytes+=bytes;++completed;
    if(tune_vpn)launch_until=measurement_seconds;
    // Adapt only from a completed, acknowledged request. Do not infer
    // upload capacity from download or increase past an observed 413 limit.
    if(tune_vpn&&s.payload==next_payload){
     double duration=elapsed(s.transfer.start);
#if LIBCURL_VERSION_NUM >= 0x080A00
     curl_off_t sent_us=0;
     if(curl_easy_getinfo(s.easy,CURLINFO_POSTTRANSFER_TIME_T,&sent_us)==CURLE_OK&&sent_us>0)duration=double(sent_us)/1e6;
#endif
     if(duration>2.5)next_payload=max(min_upload_chunk,next_payload/2);
     else if(duration<0.8)next_payload=min(payload_ceiling,next_payload*2);
    }
    break;
   }
  }
  if(cancelled())throw runtime_error("Cancelled");
  // Start new requests only before the target time; finish in-flight POSTs
  // so final throughput excludes unacknowledged or incomplete request bodies.
  if(vpn){
   curl_off_t observed=phase_bytes;
   for(auto &slot:pool.slots)if(slot.active){curl_off_t bytes=0;long code=0;curl_easy_getinfo(slot.easy,upload?CURLINFO_SIZE_UPLOAD_T:CURLINFO_SIZE_DOWNLOAD_T,&bytes);curl_easy_getinfo(slot.easy,CURLINFO_RESPONSE_CODE,&code);if(upload||(code>=200&&code<300))observed+=bytes;}
   adaptive.observe(elapsed(phase_start),observed,completed,upload,active);
  }
  fill();
  if(elapsed(last)>=0.15||active==0){
   curl_off_t total=phase_bytes;
   for(auto &s:pool.slots)if(s.active){curl_off_t n=0;curl_easy_getinfo(s.easy,upload?CURLINFO_SIZE_UPLOAD_T:CURLINFO_SIZE_DOWNLOAD_T,&n);total+=n;}
   num(state,"live_mbit",double(total)*8/max(elapsed(phase_start),0.000001)/1e6);publish();last=Clock::now();
  }
  if(active>0){int ready=0;multi_check(curl_multi_poll(pool.multi,nullptr,0,100,&ready));}
 }
 if(vpn){
  const string prefix=upload?"upload":"download";
  num(state,(prefix+"_stream_errors").c_str(),transport_errors);
  num(state,(prefix+"_peak_streams").c_str(),adaptive.peak);
  num(state,(prefix+"_stream_increases").c_str(),adaptive.increases);
  num(state,(prefix+"_stream_reductions").c_str(),adaptive.reductions);
  num(state,(prefix+"_final_stream_limit").c_str(),adaptive.limit);
  if(upload&&elapsed(phase_start)>measurement_seconds&&transport_errors>0)num(state,"upload_recovery_seconds",elapsed(phase_start)-measurement_seconds);
 }
 if(completed==0&&(!timed_download||phase_bytes<=0)){
  if(!last_transport_error.empty())throw runtime_error(last_transport_error);
  throw runtime_error(upload?"No completed uploads":"Incomplete download");
 }
 double seconds=elapsed(phase_start),rate=double(phase_bytes)*8/max(seconds,0.000001)/1e6;
 num(state,upload?"upload_mbit":"download_mbit",rate);
 num(state,upload?"upload_bytes":"download_bytes",phase_bytes);
 num(state,upload?"upload_seconds":"download_seconds",seconds);
 if(upload){num(state,"upload_chunk_bytes",next_payload);num(state,"upload_attempted_bytes",reserved);}
 if(tune_vpn){
  num(state,"upload_client_bytes",client_sent);
  num(state,"upload_rejected_bytes",client_rejected);
  num(state,"upload_unconfirmed_bytes",max(curl_off_t(0),client_sent-client_rejected-phase_bytes));
  num(state,"upload_client_mbit",double(client_sent-client_rejected)*8/max(seconds,0.000001)/1e6);
  num(state,"upload_confirmed_mbit",rate);
 }
 num(state,"live_mbit",rate);publish();
}
#include "iperf-runner.h"
static string run(const string &m){if(backend=="iperf3")return run_iperf(m);download_started=false;mode=m;if(connection)curl_easy_cleanup(connection);connection=curl_easy_init();if(state)json_object_put(state);state=json_object_new_object();put(state,"mode",m);put(state,"backend",backend);put(state,"timestamp",stamp());put(state,"server",base);put(state,"status","running");phase("route");string ip=exit_ip();put(state,"exit_ip",ip);publish();
 string ping=backend=="cloudflare"?base+"/__down?bytes=0":libre_url(mode=="vpn"?"ping":"empty");
 phase("latency");vector<double> p;int failed=0;for(int i=0;i<8;i++){try{p.push_back(request(bust(ping)).ms);}catch(const RateLimited &){throw;}catch(const exception &e){if(cancelled())throw;cerr<<stamp()<<" ["<<mode<<"/latency] "<<e.what()<<'\n';++failed;if(failed>=3&&p.empty())throw;}}if(p.size()<3)throw runtime_error("Latency: too few successful HTTPS probes");num(state,"ping_ms",median(p));num(state,"jitter_ms",jitter(p));num(state,"failed_probes",failed);num(state,"probe_count",8);publish();
 string dl=backend=="cloudflare"?base+"/__down?bytes=50000000":libre_url("garbage");
 if(backend!="cloudflare")dl+=(dl.find('?')==string::npos?"?":"&")+string(mode=="vpn"?"ckSize=100":automatic_selection?"ckSize=32":"ckSize=50");
 measure_parallel(dl,false);
 string ul=backend=="cloudflare"?base+"/__up":libre_url("empty");
 measure_parallel(ul,true);
 put(state,"stage","done");put(state,"status","done");publish();return ip;
}
// Fixed queues; no ranking or selection requests.
using TestEndpoint=pair<string,string>;
static const vector<TestEndpoint> direct_servers={{"librespeed","https://speedtest.59telecom.ru/backend"},{"librespeed","https://st-mc.prits.ru/backend"},{"librespeed","https://speedtest.galsnet.ru/backend"},{"librespeed","https://test.ppcom.ru/backend"},{"librespeed","https://speedtest.intercon.ru/backend"},{"librespeed","https://spd-rudp.hostkey.ru"}};
static const vector<TestEndpoint> vpn_servers={{"cloudflare","https://speed.cloudflare.com"},{"librespeed","https://www.librespeed.fi/backend"},{"librespeed","https://speed.fs-it.systems/backend"},{"librespeed","https://ams.speedtest.clouvider.net/backend"},{"librespeed","https://speedtest.cesnet.cz/backend"},{"librespeed","https://amsspeed.sharktech.net/backend"},{"librespeed","https://librespeed.turris.cz/backend"},{"librespeed","https://fra.speedtest.clouvider.net/backend"},{"librespeed","https://lon.speedtest.clouvider.net/backend"},{"librespeed","https://st-be-rm2.infra.garr.it"},{"librespeed","https://speedtest1.sox.rs/librespeed/backend"},{"librespeed","https://speed1.e-caps.net/backend"},{"librespeed","https://argalasti.skoultsos.eu/backend"},{"librespeed","https://nyc.speedtest.clouvider.net/backend"},{"librespeed","https://librespeed-dtw.rackgenius.com/backend"},{"librespeed","https://mispeed.rackgenius.com/backend"},{"librespeed","https://speedtest.kamilszczepanski.com"},{"librespeed","https://atl.speedtest.clouvider.net/backend"},{"librespeed","https://chispeed.sharktech.net/backend"},{"librespeed","https://denspeed.sharktech.net/backend"},{"librespeed","https://lasspeed.sharktech.net/backend"},{"librespeed","https://la.speedtest.clouvider.net/backend"},{"librespeed","https://laxspeed.sharktech.net/backend"},{"librespeed","https://librespeed.a573.net/backend"},{"librespeed","https://speedtest.59telecom.ru/backend"},{"librespeed","https://st-mc.prits.ru/backend"},{"librespeed","https://speedtest.galsnet.ru/backend"},{"librespeed","https://test.ppcom.ru/backend"},{"librespeed","https://speedtest.intercon.ru/backend"},{"librespeed","https://spd-rudp.hostkey.ru"}};
// Official LibreSpeed catalog, as used by GTK4 Speedtest. Resolve relative
// paths with libcurl, not by guessing the server's backend directory.
static string url_part(CURLU *u,CURLUPart part){
 char *raw=nullptr;if(curl_url_get(u,part,&raw,0)!=CURLUE_OK)return {};
 string result=raw;curl_free(raw);return result;
}
static string json_field(json_object *o,const char *name){
 json_object *v=nullptr;
 return json_object_object_get_ex(o,name,&v)&&json_object_is_type(v,json_type_string)?json_object_get_string(v):"";
}
static vector<TestEndpoint> parse_vpn_catalog(const string &raw){
 vector<TestEndpoint> entries;
 unique_ptr<json_object,decltype(&json_object_put)> doc(json_tokener_parse(raw.c_str()),json_object_put);
 if(!doc||!json_object_is_type(doc.get(),json_type_array))return entries;
 for(size_t i=0;i<min<size_t>(64,json_object_array_length(doc.get()));++i){
  auto *row=json_object_array_get_idx(doc.get(),i);if(!json_object_is_type(row,json_type_object))continue;
  string root=json_field(row,"server");if(root.rfind("//",0)==0)root="https:"+root;
  if(root.rfind("https://",0)!=0||root.size()>512||root.find_first_of("@?# \r\n\t")!=string::npos)continue;
  if(root.back()!='/')root+='/';
  unique_ptr<CURLU,decltype(&curl_url_cleanup)> u(curl_url(),curl_url_cleanup);
  if(!u||curl_url_set(u.get(),CURLUPART_URL,root.c_str(),0)!=CURLUE_OK)continue;
  const string host=url_part(u.get(),CURLUPART_HOST),port=url_part(u.get(),CURLUPART_PORT);
  if(host.find('.')==string::npos||host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")!=string::npos||host.find_first_not_of("0123456789.")==string::npos||!port.empty())continue;
  array<string,4> urls;
  const array<const char*,4> keys={"dlURL","ulURL","pingURL","getIpURL"};
  bool valid=true;
  for(size_t k=0;k<keys.size();++k){
   const auto rel=json_field(row,keys[k]);
   if(rel.empty()||rel.size()>512||rel.find_first_of("@# \r\n\t")!=string::npos){valid=false;break;}
   unique_ptr<CURLU,decltype(&curl_url_cleanup)> part(curl_url_dup(u.get()),curl_url_cleanup);
   if(!part||curl_url_set(part.get(),CURLUPART_URL,rel.c_str(),0)!=CURLUE_OK||
      url_part(part.get(),CURLUPART_SCHEME)!="https"||url_part(part.get(),CURLUPART_HOST)!=host||
      url_part(part.get(),CURLUPART_PORT)!=port||!url_part(part.get(),CURLUPART_USER).empty()||
      !url_part(part.get(),CURLUPART_PASSWORD).empty()||!url_part(part.get(),CURLUPART_FRAGMENT).empty()){valid=false;break;}
   urls[k]=url_part(part.get(),CURLUPART_URL);if(urls[k].empty()){valid=false;break;}
  }
  if(!valid)continue;
  unique_ptr<CURLU,decltype(&curl_url_cleanup)> dl(curl_url(),curl_url_cleanup);
  if(!dl||curl_url_set(dl.get(),CURLUPART_URL,urls[0].c_str(),0)!=CURLUE_OK)continue;
  const string path=url_part(dl.get(),CURLUPART_PATH);
  const auto slash=path.rfind('/');if(slash==string::npos)continue;
  const string key="https://"+host+path.substr(0,slash);
  if(vpn_catalog_urls.count(key))continue;
  vpn_catalog_urls.emplace(key,urls);entries.emplace_back("librespeed",key);
 }
 return entries;
}
static vector<TestEndpoint> load_vpn_catalog(){
 const string file=dir+"/vpn-catalog.json",attempt=dir+"/vpn-catalog-attempt";
 auto read_cache=[&](){
  struct stat st{};if(stat(file.c_str(),&st)!=0||st.st_size<=0||st.st_size>65536)return string{};
  ifstream f(file);return string(istreambuf_iterator<char>(f),istreambuf_iterator<char>());
 };
 string cached=read_cache();struct stat st{};
 const auto now=time(nullptr);
 if(stat(attempt.c_str(),&st)!=0||now-st.st_mtime>=900){
  {ofstream marker(attempt);marker<<now;}
  unique_ptr<CURL,decltype(&curl_easy_cleanup)> c(curl_easy_init(),curl_easy_cleanup);
  if(c){
   Transfer t;t.capture=true;char detail[CURL_ERROR_SIZE]={};
   configure_request(c.get(),t,"https://librespeed.org/backend-servers/servers.php",0,false,detail);
   curl_easy_setopt(c.get(),CURLOPT_CONNECTTIMEOUT_MS,1500L);curl_easy_setopt(c.get(),CURLOPT_TIMEOUT_MS,3000L);
   const auto rc=curl_easy_perform(c.get());long code=0;curl_easy_getinfo(c.get(),CURLINFO_RESPONSE_CODE,&code);
   if(cancelled())throw runtime_error("Cancelled");
   if(rc==CURLE_OK&&code==200){
    vpn_catalog_urls.clear();auto fresh=parse_vpn_catalog(t.body);
    if(!fresh.empty()){
     const string tmp=file+".new";ofstream out(tmp);out<<t.body;out.close();
     if(!out||rename(tmp.c_str(),file.c_str())!=0)unlink(tmp.c_str());
     return fresh;
    }
   }
  }
 }
 vpn_catalog_urls.clear();return parse_vpn_catalog(cached);
}
static bool retryable_endpoint_failure(const exception &e){
 if(cancelled())return false;
 if(dynamic_cast<const IperfError*>(&e))return true;
 if(dynamic_cast<const RateLimited*>(&e))return cooldown_remaining()>0;
 const string msg=e.what();
 return msg.find("(curl ")!=string::npos||msg.find("HTTP ")!=string::npos||
        msg=="Incomplete download"||msg=="Incomplete upload"||
        msg=="Exit IP unavailable; route not confirmed"||msg=="Latency: too few successful HTTPS probes"||
        msg=="No completed uploads";
}
static string preference_path(const string &selected){return dir+"/last-success-"+selected+(selected=="vpn"?"-v2":"");}
// This is a soft preference, not an operator cooldown. Explicit selection
// still works; HTTP 429 remains enforced separately.
static string vpn_penalty_path(const string &url){
 uint64_t h=UINT64_C(14695981039346656037);
 for(unsigned char c:url){h^=c;h*=UINT64_C(1099511628211);}
 return dir+"/vpn-degraded-"+to_string(h);
}
static bool vpn_degraded(const string &url){
 long long until=0;ifstream f(vpn_penalty_path(url));f>>until;
 return until>static_cast<long long>(time(nullptr));
}
static void mark_vpn_degraded(const string &url){
 const string path=vpn_penalty_path(url),tmp=path+".new";
 ofstream f(tmp);f<<static_cast<long long>(time(nullptr))+300<<"\n";f.close();
 if(!f||rename(tmp.c_str(),path.c_str())!=0)unlink(tmp.c_str());
}
static bool vpn_good_result(){
 json_object *d=nullptr,*u=nullptr;
 return json_object_object_get_ex(state,"download_mbit",&d)&&json_object_object_get_ex(state,"upload_mbit",&u)&&
        json_object_get_double(d)>=5.0&&json_object_get_double(u)>=5.0;
}
static vector<TestEndpoint> automatic_queue(const string &selected,bool with_iperf){
 vector<TestEndpoint> catalog;
 if(with_iperf&&selected=="direct")for(const auto &url:iperf_servers)catalog.emplace_back("iperf3",url);
 const auto &https=selected=="vpn"?vpn_servers:direct_servers;
 if(selected=="vpn"){
  const auto fresh=load_vpn_catalog();
  // Keep Cloudflare and known priorities; append new catalog entries before domestic fallback.
  for(const auto &v:https)if(find(direct_servers.begin(),direct_servers.end(),v)==direct_servers.end())catalog.push_back(v);
  for(const auto &v:fresh)if(find(catalog.begin(),catalog.end(),v)==catalog.end())catalog.push_back(v);
  for(const auto &v:direct_servers)if(find(catalog.begin(),catalog.end(),v)==catalog.end())catalog.push_back(v);
  // TCP remains available for explicit tests and as a last resort, not a default.
  if(with_iperf&&auth.empty())for(const auto &url:vpn_iperf_servers)catalog.emplace_back("iperf3",url);
 }else catalog.insert(catalog.end(),https.begin(),https.end());
 // Remember only complete tests, for ten minutes. No active ranking/probes.
 ifstream cached(preference_path(selected));long long when=0;string eng,url;
 if(cached>>when>>eng>>url){
  const auto now=static_cast<long long>(time(nullptr));
  auto it=find(catalog.begin(),catalog.end(),TestEndpoint{eng,url});
  if(it!=catalog.end()&&when<=now&&now-when<600&&(selected!="vpn"||(!vpn_degraded(url)&&eng!="iperf3")))rotate(catalog.begin(),it,it+1);
 }
 if(selected=="vpn"){
  // Soft failures reorder HTTPS peers, but must not promote untested TCP over HTTPS.
  auto tcp=stable_partition(catalog.begin(),catalog.end(),[](const TestEndpoint &v){return v.first!="iperf3";});
  stable_partition(catalog.begin(),tcp,[](const TestEndpoint &v){return !vpn_degraded(v.second);});
  stable_partition(tcp,catalog.end(),[](const TestEndpoint &v){return !vpn_degraded(v.second);});
 }
 return catalog;
}
static void remember_endpoint(const string &selected){
 const string path=preference_path(selected),tmp=path+".new";
 ofstream f(tmp);f<<static_cast<long long>(time(nullptr))<<" "<<backend<<" "<<base<<"\n";f.close();
 if(!f||rename(tmp.c_str(),path.c_str())!=0)unlink(tmp.c_str());
}
static bool choose_auto_server(size_t &next,const vector<TestEndpoint> &catalog){
 while(next<catalog.size()){
  backend=catalog[next].first;base=catalog[next++].second;
  if(cooldown_remaining()==0)return true;
 }
 return false;
}
// Detach the worker from rpcd's process and inherited descriptors; preserve flock fd 9.
static int detach_worker(){
 pid_t p=fork();if(p<0)return -1;if(p>0)return 1;
 if(setsid()<0)_exit(2);
 DIR *fds=opendir("/proc/self/fd");
 if(!fds)_exit(2);
 int own=dirfd(fds);
 while(auto *e=readdir(fds)){char *end=nullptr;long n=strtol(e->d_name,&end,10);if(end&&*end==0&&n>2&&n!=9&&n!=own)close(static_cast<int>(n));}
 closedir(fds);return 0;
}
int main(int argc,char **argv){bool detach=argc>1&&string(argv[1])=="--detach";if(detach){--argc;++argv;}if(argc==2&&string(argv[1])=="--selftest"){if(cooldown_key("https://fra.speedtest.clouvider.net/backend")!="clouvider"||cooldown_key("https://ams.speedtest.clouvider.net/backend")!="clouvider"||cooldown_key("https://speed.cloudflare.com")!="cloudflare"||cooldown_key("https://speedtest.cesnet.cz/backend")!="cesnet"||cooldown_key("https://speedtest.59telecom.ru/backend")!="59telecom"||cooldown_key("https://test.ppcom.ru/backend")!="ppcom"||cooldown_key("https://speedtest.intercon.ru/backend")!="intercon"||cooldown_key("https://st-mc.prits.ru/backend")!="prits"||cooldown_key("https://speedtest.galsnet.ru/backend")!="galsnet"||cooldown_key("https://www.librespeed.fi/backend")!="helsinki"||cooldown_key("https://speed.fs-it.systems/backend")!="fsit"||median({1,5,3,7})!=4||jitter({10,12,16})!=3||value_line("a=1\nip=foo\n","ip=")!="foo")return 1;cout<<"selftest OK\n";return 0;}
 if(argc!=7){cerr<<"usage: speedtest-ng-plus MODE BACKEND HTTPS_BASE PORT RUNTIME HISTORY\n";return 2;}string selected=argv[1];backend=argv[2];base=argv[3];string port=argv[4];dir=argv[5];history=argv[6];if(const char *a=getenv("SPEEDTEST_PROXY_AUTH"))auth=a;while(!base.empty()&&base.back()=='/')base.pop_back();if((selected!="direct"&&selected!="vpn"&&selected!="compare")||(backend!="cloudflare"&&backend!="librespeed"&&backend!="auto"&&backend!="auto-direct"&&backend!="auto-vpn"&&backend!="iperf3")||(backend=="iperf3"?(selected=="compare"||!known_iperf(base,selected)):base.rfind("https://",0)!=0)||(backend=="auto-direct"&&selected!="direct")||(backend=="auto-vpn"&&selected!="vpn")||base.find_first_of("?#@\r\n\t ")!=string::npos||port.empty()||port.find_first_not_of("0123456789")!=string::npos||port.size()>5||stoi(port)<1||stoi(port)>65535)return 2;proxy="socks5h://127.0.0.1:"+port;
 if(const char *d=getenv("SPEEDTEST_DIRECT_PORT")){string v=d;if(v.empty()||v.size()>5||v.find_first_not_of("0123456789")!=string::npos||stoi(v)<1||stoi(v)>65535)return 2;direct_proxy="socks5h://127.0.0.1:"+v;}
 umask(0077);if(detach){int r=detach_worker();if(r!=0)return r>0?0:2;}curl_global_init(CURL_GLOBAL_DEFAULT);int rc=0;
 try {
  mode=selected;stage="route";const bool with_iperf=backend=="auto-direct"||backend=="auto-vpn";automatic_selection=backend=="auto"||with_iperf;check_cooldown();
  const auto catalog=automatic_selection?automatic_queue(selected,with_iperf):vector<TestEndpoint>{};
  size_t next=0;
  if(automatic_selection&&!choose_auto_server(next,catalog))throw runtime_error("All eligible test operators are cooling down. Try again after the indicated pause.");
  if(selected=="compare"){
   string a,b,directError;
   try{a=run("direct");record();}catch(const RateLimited &){throw;}catch(const exception&e){if(cancelled())throw;directError=e.what();put(state,"error",directError);put(state,"status","error");record();publish();}
   b=run("vpn");
   if(!a.empty()&&a==b)put(state,"warning","Same exit IP: VPN route not confirmed");
   else if(!directError.empty())put(state,"warning","DIRECT failed: "+directError+"; VPN route not independently compared");
   record();publish();
  }else{
   for(;;){
    try{run(selected);if(automatic_selection){
     if(selected!="vpn"||(backend!="iperf3"&&vpn_good_result())){
      if(selected=="vpn")unlink(vpn_penalty_path(base).c_str());
      remember_endpoint(selected);
     }else {mark_vpn_degraded(base);unlink(preference_path(selected).c_str());}
    }break;}
    catch(const exception &e){
     // Once meaningful download data has arrived, never silently start a second test.
     // A failed upload leaves the completed download visible; the next click may select a new server.
     if(automatic_selection){
      unlink(preference_path(selected).c_str());
      if(selected=="vpn"&&!cancelled()&&retryable_endpoint_failure(e)&&!dynamic_cast<const RateLimited*>(&e))mark_vpn_degraded(base);
     }
     if(!automatic_selection||download_started||stage=="upload"||!retryable_endpoint_failure(e))throw;
     const string failed_base=base;
     if(!choose_auto_server(next,catalog))throw;
     cerr<<stamp()<<" ["<<mode<<"/"<<stage<<"] "<<failed_base<<": "<<e.what()<<"; restarting on "<<base<<'\n';
     // Never combine partial results or repeat a failed endpoint in this test.
    }
   }
   record();
  }
 }catch(const exception&e){if(!cancelled())cerr<<stamp()<<" ["<<mode<<"/"<<stage<<"] "<<e.what()<<'\n';if(!state)state=json_object_new_object();put(state,"error",e.what());put(state,"status",cancelled()?"cancelled":"error");try{publish();}catch(...){}rc=1;}
 if(connection)curl_easy_cleanup(connection);
 if(state)json_object_put(state);
 curl_global_cleanup();return rc;
}
