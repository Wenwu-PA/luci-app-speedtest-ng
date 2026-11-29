// SPDX-License-Identifier: GPL-3.0-only
#include <curl/curl.h>
#include <json-c/json.h>
#include <algorithm>
#include <array>
#include <deque>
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
static Clock::time_point last, phase_start;
static curl_off_t phase_bytes=0;
static constexpr double measurement_seconds=10.0;
static constexpr int download_chunks=16, upload_chunks=40, upload_streams=4;
static constexpr curl_off_t upload_chunk_bytes=16000000;
static constexpr curl_off_t vpn_upload_chunk_bytes=8000000;
static constexpr int vpn_upload_chunks=80;
static constexpr double vpn_live_window=2.0;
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
 if(host=="speed.cloudflare.com")return "cloudflare";
 if(host=="fast.kabi.tk")return "kabi";
 if(host=="finew.openspeed.org")return "dhig";
 if(host=="speedtest.kamilszczepanski.com")return "inea";
 if(host=="speedtest.cesnet.cz")return "cesnet";
 if(host=="librespeed.turris.cz")return "turris";
 if(host=="spd-rudp.hostkey.ru")return "hostkey";
 auto suffix=[&](const string &s){return host.size()>s.size()&&host.compare(host.size()-s.size(),s.size(),s)==0;};
 if(suffix(".speedtest.clouvider.net"))return "clouvider";
 if(suffix(".sharktech.net"))return "sharktech";
 if(suffix(".backend.librespeed.org"))return "librespeed";
 return "custom";
}
static long long remaining_file(const string &name){
 long long until=0;ifstream f(dir+"/"+name);f>>until;
 const auto now=static_cast<long long>(time(nullptr));
 return until>now?until-now:0;
}
static long long cooldown_remaining(){
 return backend=="auto"?0LL:remaining_file("cooldown-"+cooldown_key(base));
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
struct Transfer {Clock::time_point start=Clock::now(); bool capture=false, measure=false, upload=false; size_t received=0; string body; curl_off_t remaining=0;};
static size_t write_cb(char *p,size_t s,size_t n,void *u){auto *t=static_cast<Transfer*>(u);size_t z=s*n;t->received+=z;if(t->received>64ULL*1024*1024)return 0;if(t->capture){if(t->body.size()+z>65536)return 0;t->body.append(p,z);}return z;}
static size_t read_cb(char *p,size_t s,size_t n,void *u){auto *t=static_cast<Transfer*>(u);size_t z=static_cast<size_t>(min<curl_off_t>(s*n,t->remaining));memset(p,'x',z);t->remaining-=z;return z;}
static int progress(void *u,curl_off_t,curl_off_t down,curl_off_t,curl_off_t up){auto *t=static_cast<Transfer*>(u);if(cancelled())return 1;if(t->measure&&elapsed(last)>=0.15){double sec=elapsed(phase_start);num(state,"live_mbit",sec>0?double(phase_bytes+(t->upload?up:down))*8/sec/1e6:0);try{publish();}catch(...){return 1;}last=Clock::now();}return 0;}
struct Response {string body; double ms=0, mbit=0; curl_off_t bytes=0;};
static string curl_error(CURLcode rc,const char *detail){return string(curl_easy_strerror(rc))+" (curl "+to_string(static_cast<int>(rc))+")"+(detail[0]?string(": ")+detail:"");}
static void configure_request(CURL *h,Transfer &t,const string &url,curl_off_t upload,bool measure,char *detail){
 curl_easy_reset(h);
 curl_easy_setopt(h,CURLOPT_ERRORBUFFER,detail);curl_easy_setopt(h,CURLOPT_URL,url.c_str());curl_easy_setopt(h,CURLOPT_PROTOCOLS_STR,"https");curl_easy_setopt(h,CURLOPT_FOLLOWLOCATION,0L);curl_easy_setopt(h,CURLOPT_CONNECTTIMEOUT,measure?8L:4L);curl_easy_setopt(h,CURLOPT_TIMEOUT,measure?40L:6L);curl_easy_setopt(h,CURLOPT_NOSIGNAL,1L);curl_easy_setopt(h,CURLOPT_LOW_SPEED_LIMIT,1L);curl_easy_setopt(h,CURLOPT_LOW_SPEED_TIME,10L);curl_easy_setopt(h,CURLOPT_SSL_VERIFYPEER,1L);curl_easy_setopt(h,CURLOPT_SSL_VERIFYHOST,2L);curl_easy_setopt(h,CURLOPT_USERAGENT,"Speedtest-NG-Plus/0.1");curl_easy_setopt(h,CURLOPT_HTTP_VERSION,CURL_HTTP_VERSION_1_1);curl_easy_setopt(h,CURLOPT_WRITEFUNCTION,write_cb);curl_easy_setopt(h,CURLOPT_WRITEDATA,&t);curl_easy_setopt(h,CURLOPT_NOPROGRESS,0L);curl_easy_setopt(h,CURLOPT_XFERINFOFUNCTION,progress);curl_easy_setopt(h,CURLOPT_XFERINFODATA,&t);curl_easy_setopt(h,CURLOPT_BUFFERSIZE,65536L);curl_easy_setopt(h,CURLOPT_UPLOAD_BUFFERSIZE,65536L);
 if(const char *ca=getenv("SSL_CERT_FILE"))curl_easy_setopt(h,CURLOPT_CAINFO,ca);
 if(mode=="vpn"||!direct_proxy.empty()){curl_easy_setopt(h,CURLOPT_PROXY,(mode=="vpn"?proxy:direct_proxy).c_str());curl_easy_setopt(h,CURLOPT_PROXYTYPE,CURLPROXY_SOCKS5_HOSTNAME);curl_easy_setopt(h,CURLOPT_NOPROXY,"");if(mode=="vpn"&&!auth.empty())curl_easy_setopt(h,CURLOPT_PROXYUSERPWD,auth.c_str());}else{curl_easy_setopt(h,CURLOPT_PROXY,"");curl_easy_setopt(h,CURLOPT_NOPROXY,"*");}
 if(upload){curl_easy_setopt(h,CURLOPT_POST,1L);curl_easy_setopt(h,CURLOPT_POSTFIELDSIZE_LARGE,upload);curl_easy_setopt(h,CURLOPT_READFUNCTION,read_cb);curl_easy_setopt(h,CURLOPT_READDATA,&t);}
}
static Response request(const string &url,bool capture=false,curl_off_t upload=0,bool measure=false,long probe_timeout_ms=0){
 if(cancelled())throw runtime_error("Cancelled");
 check_cooldown();
 if(!connection)throw runtime_error("curl init failed");
 Transfer t;t.capture=capture;t.measure=measure;t.upload=upload>0;t.remaining=upload;
 auto h=connection;char detail[CURL_ERROR_SIZE]={};configure_request(h,t,url,upload,measure,detail);
 if(probe_timeout_ms>0){
  curl_easy_setopt(h,CURLOPT_CONNECTTIMEOUT_MS,min(1500L,probe_timeout_ms));
  curl_easy_setopt(h,CURLOPT_TIMEOUT_MS,probe_timeout_ms);
  curl_easy_setopt(h,CURLOPT_EXPECT_100_TIMEOUT_MS,0L);
 }
 t.start=Clock::now();last=t.start; CURLcode rc=curl_easy_perform(h);long code=0;curl_easy_getinfo(h,CURLINFO_RESPONSE_CODE,&code);check_rate_limit(h,code);if(rc!=CURLE_OK)throw runtime_error(cancelled()?"Cancelled":string(stage)+": "+curl_error(rc,detail));if(code<200||code>=300)throw runtime_error("HTTP "+to_string(code));double seconds=0,ttfb=0;curl_easy_getinfo(h,CURLINFO_TOTAL_TIME,&seconds);curl_easy_getinfo(h,CURLINFO_STARTTRANSFER_TIME,&ttfb);curl_off_t bytes=0;curl_easy_getinfo(h,upload?CURLINFO_SIZE_UPLOAD_T:CURLINFO_SIZE_DOWNLOAD_T,&bytes);if(upload&&bytes!=upload)throw runtime_error("Incomplete upload");Response r;r.body=move(t.body);r.ms=ttfb*1000;r.bytes=bytes;r.mbit=seconds>0?double(bytes)*8/seconds/1e6:0;return r;
}
static string bust(const string &u){return u+(u.find('?')==string::npos?"?":"&")+"r="+to_string(Clock::now().time_since_epoch().count());}
static string value_line(const string &s,const string &key){size_t p=0;while(p<s.size()){auto e=s.find('\n',p);if(e==string::npos)e=s.size();if(s.compare(p,key.size(),key)==0)return s.substr(p+key.size(),e-p-key.size());p=e+1;}return "";}
static double median(vector<double> v){sort(v.begin(),v.end());return v.size()%2?v[v.size()/2]:(v[v.size()/2-1]+v[v.size()/2])/2;}
static double jitter(const vector<double>&v){double n=0;for(size_t i=1;i<v.size();++i)n+=abs(v[i]-v[i-1]);return v.size()>1?n/(v.size()-1):0;}
static void record(){json_object *a=json_object_from_file(history.c_str());if(!a||!json_object_is_type(a,json_type_array)){if(a)json_object_put(a);a=json_object_new_array();}while(json_object_array_length(a)>=50)json_object_array_del_idx(a,0,1);json_object_array_add(a,json_object_get(state));try{save(history,a);}catch(...){json_object_put(a);throw;}json_object_put(a);}
static string exit_ip(){string ip;
 if(backend=="cloudflare"){auto r=request(base+"/cdn-cgi/trace",true);ip=value_line(r.body,"ip=");put(state,"location",value_line(r.body,"colo="));}else{auto r=request(bust(base+"/getIP.php"),true);auto *j=json_tokener_parse(r.body.c_str());json_object *v=nullptr;if(j&&json_object_object_get_ex(j,"processedString",&v))ip=json_object_get_string(v);if(j)json_object_put(j);if(ip.empty())ip=r.body;auto sep=ip.find(" - ");if(sep!=string::npos)ip.resize(sep);}
 while(!ip.empty()&&(ip.back()=='\n'||ip.back()=='\r'||ip.back()==' '))ip.pop_back();
 unsigned char addr[16];char normalized[INET6_ADDRSTRLEN];int family=inet_pton(AF_INET,ip.c_str(),addr)==1?AF_INET:inet_pton(AF_INET6,ip.c_str(),addr)==1?AF_INET6:0;
 if(!family||!inet_ntop(family,addr,normalized,sizeof normalized))throw runtime_error("Exit IP unavailable; route not confirmed");
 return normalized;
}

// Transfer bounded chunks until we have a useful measurement window.
static void measure_phase(const string &name,const string &url,curl_off_t upload){
 phase(name);
 const int max_chunks=upload?upload_chunks:download_chunks;
 num(state,"target_seconds",measurement_seconds);
 for(int i=0;i<max_chunks;i++){
  auto r=request(bust(url),false,upload,true);
  if(!upload&&(r.bytes<1000000||(backend=="cloudflare"&&r.bytes!=50000000)))throw runtime_error("Incomplete download");
  phase_bytes+=r.bytes;
  const double secs=elapsed(phase_start);
  const double rate=double(phase_bytes)*8/max(secs,0.000001)/1e6;
  num(state,"live_mbit",rate);publish();
  if(secs>=measurement_seconds)break;
 }
 const double rate=double(phase_bytes)*8/max(elapsed(phase_start),0.000001)/1e6;
 num(state,upload?"upload_mbit":"download_mbit",rate);
 num(state,upload?"upload_bytes":"download_bytes",phase_bytes);
 num(state,upload?"upload_seconds":"download_seconds",elapsed(phase_start));
 num(state,"live_mbit",rate);publish();
}
// Four independent HTTP/1.1 uploads in one event loop.
struct UploadSlot {
 CURL *easy=nullptr; Transfer transfer; char error[CURL_ERROR_SIZE]={}; bool active=false;
};
struct UploadPool {
 CURLM *multi=curl_multi_init();
 curl_slist *headers=nullptr;
 array<UploadSlot,upload_streams> slots{};
 ~UploadPool(){
  for(auto &s:slots)if(s.easy){if(s.active&&multi)curl_multi_remove_handle(multi,s.easy);curl_easy_cleanup(s.easy);}
  if(multi)curl_multi_cleanup(multi);
  curl_slist_free_all(headers);
 }
};
static void multi_check(CURLMcode rc){if(rc!=CURLM_OK)throw runtime_error(string("Upload event loop: ")+curl_multi_strerror(rc));}
static void measure_upload(const string &url){
 const bool vpn=mode=="vpn";
 const auto chunk_bytes=vpn?vpn_upload_chunk_bytes:upload_chunk_bytes;
 const int max_chunks=vpn?vpn_upload_chunks:upload_chunks;
 phase("upload");
 num(state,"target_seconds",measurement_seconds);
 num(state,"upload_streams",upload_streams);
 if(vpn)num(state,"upload_chunk_bytes",chunk_bytes);
 UploadPool pool;
 if(!pool.multi)throw runtime_error("Upload multi init failed");
 pool.headers=curl_slist_append(nullptr,"Expect:");
 if(!pool.headers)throw runtime_error("Upload header allocation failed");
 multi_check(curl_multi_setopt(pool.multi,CURLMOPT_MAX_TOTAL_CONNECTIONS,long(upload_streams)));
 int launched=0,active=0,completed=0;
 deque<pair<double,curl_off_t>> confirmed{{0.0,0}};
 vector<double> response_wait;
 double drain_start=-1;
 auto launch=[&](UploadSlot &s){
  if(!s.easy)s.easy=curl_easy_init();
  if(!s.easy)throw runtime_error("Upload init failed");
  s.transfer=Transfer{};s.transfer.upload=true;s.transfer.remaining=chunk_bytes;
  memset(s.error,0,sizeof s.error);
  configure_request(s.easy,s.transfer,bust(url)+"&stream="+to_string(launched),chunk_bytes,true,s.error);
  curl_easy_setopt(s.easy,CURLOPT_NOPROGRESS,1L);
  curl_easy_setopt(s.easy,CURLOPT_HTTPHEADER,pool.headers);
  multi_check(curl_multi_add_handle(pool.multi,s.easy));
  s.active=true;++active;++launched;
 };
 for(auto &s:pool.slots)launch(s);
 last=Clock::now();
 while(active>0){
  if(cancelled())throw runtime_error("Cancelled");
  int running=0;multi_check(curl_multi_perform(pool.multi,&running));
  int queued=0;
  while(auto *msg=curl_multi_info_read(pool.multi,&queued)){
   if(msg->msg!=CURLMSG_DONE)continue;
   for(auto &s:pool.slots)if(s.active&&s.easy==msg->easy_handle){
    auto result=msg->data.result;long code=0;curl_off_t bytes=0;
    curl_easy_getinfo(s.easy,CURLINFO_RESPONSE_CODE,&code);
    check_rate_limit(s.easy,code);
    curl_easy_getinfo(s.easy,CURLINFO_SIZE_UPLOAD_T,&bytes);
    multi_check(curl_multi_remove_handle(pool.multi,s.easy));s.active=false;--active;
    if(result!=CURLE_OK)throw runtime_error("Upload: "+curl_error(result,s.error));
    if(code<200||code>=300)throw runtime_error("Upload HTTP "+to_string(code));
    if(bytes!=chunk_bytes)throw runtime_error("Incomplete upload");
    if(vpn){
#if LIBCURL_VERSION_NUM >= 0x080a00
     curl_off_t sent=0,done=0;
     if(curl_easy_getinfo(s.easy,CURLINFO_POSTTRANSFER_TIME_T,&sent)==CURLE_OK&&sent>0&&
        curl_easy_getinfo(s.easy,CURLINFO_TOTAL_TIME_T,&done)==CURLE_OK&&done>=sent)
      response_wait.push_back(double(done-sent)/1000.0);
#endif
    }
    phase_bytes+=bytes;++completed;
    break;
   }
  }
  if(cancelled())throw runtime_error("Cancelled");
  // Start new requests only before the target time; finish in-flight POSTs
  // so final throughput excludes unacknowledged or incomplete request bodies.
  if(elapsed(phase_start)<measurement_seconds)
   for(auto &s:pool.slots)if(!s.active&&launched<max_chunks)launch(s);
  if(vpn&&drain_start<0&&(elapsed(phase_start)>=measurement_seconds||launched>=max_chunks))
   drain_start=elapsed(phase_start);
  if(elapsed(last)>=0.15||active==0){
   curl_off_t total=phase_bytes;
   for(auto &s:pool.slots)if(s.active){curl_off_t n=0;curl_easy_getinfo(s.easy,CURLINFO_SIZE_UPLOAD_T,&n);total+=n;}
   if(vpn){
    const double now=elapsed(phase_start);
    // Report only bytes from successful complete HTTP POSTs, not bytes queued into SOCKS.
    confirmed.emplace_back(now,phase_bytes);
    while(confirmed.size()>1&&confirmed[1].first<=now-vpn_live_window)confirmed.pop_front();
    const double span=now-confirmed.front().first;
    const double live=now>=vpn_live_window&&span>0?double(phase_bytes-confirmed.front().second)*8/span/1e6:0;
    num(state,"live_mbit",live);
    num(state,"upload_local_mbit",double(total)*8/max(now,0.000001)/1e6);
    num(state,"upload_confirmed_bytes",phase_bytes);
    num(state,"upload_active_streams",active);
   }else{
    num(state,"live_mbit",double(total)*8/max(elapsed(phase_start),0.000001)/1e6);
   }
   publish();last=Clock::now();
  }
  if(active>0){int ready=0;multi_check(curl_multi_poll(pool.multi,nullptr,0,100,&ready));}
 }
 if(completed==0)throw runtime_error("No completed uploads");
 double seconds=elapsed(phase_start),rate=double(phase_bytes)*8/max(seconds,0.000001)/1e6;
 num(state,"upload_mbit",rate);num(state,"upload_bytes",phase_bytes);num(state,"upload_seconds",seconds);
 if(vpn){
  num(state,"upload_confirmed_bytes",phase_bytes);
  num(state,"upload_active_streams",0);
  num(state,"upload_requests",completed);
  num(state,"upload_drain_seconds",drain_start<0?0.0:max(0.0,seconds-drain_start));
  if(!response_wait.empty()){
   num(state,"upload_response_wait_ms",median(response_wait));
   num(state,"upload_response_wait_max_ms",*max_element(response_wait.begin(),response_wait.end()));
  }
 }
 num(state,"live_mbit",rate);publish();
}
static string run(const string &m){mode=m;if(connection)curl_easy_cleanup(connection);connection=curl_easy_init();if(state)json_object_put(state);state=json_object_new_object();put(state,"mode",m);put(state,"backend",backend);put(state,"timestamp",stamp());put(state,"server",base);put(state,"status","running");phase("route");string ip=exit_ip();put(state,"exit_ip",ip);publish();
 string ping=backend=="cloudflare"?base+"/__down?bytes=0":base+"/empty.php";
 phase("latency");vector<double> p;int failed=0;for(int i=0;i<8;i++){try{p.push_back(request(bust(ping)).ms);}catch(const RateLimited &){throw;}catch(const exception &e){if(cancelled())throw;cerr<<stamp()<<" ["<<mode<<"/latency] "<<e.what()<<'\n';++failed;if(failed>=3&&p.empty())throw;}}if(p.size()<3)throw runtime_error("Latency: too few successful HTTPS probes");num(state,"ping_ms",median(p));num(state,"jitter_ms",jitter(p));num(state,"failed_probes",failed);num(state,"probe_count",8);publish();
 string dl=backend=="cloudflare"?base+"/__down?bytes=50000000":base+"/garbage.php?ckSize=50";
 measure_phase("download",dl,0);
 string ul=backend=="cloudflare"?base+"/__up":base+"/empty.php";
 measure_upload(ul);
 put(state,"stage","done");put(state,"status","done");publish();return ip;
}
// A balanced estimate penalizes a bottleneck in either direction; latency is a tie-breaker.
static double endpoint_score(double down,double up,double latency){
 if(!isfinite(down)||!isfinite(up)||!isfinite(latency)||down<=0||up<=0||latency<0)return 0;
 return (2.0/(1.0/down+1.0/up))/(1.0+latency/500.0);
}
struct EndpointProbe {
 string engine,url;
 double latency=0,score=0,down=0,up=0;
};
static void probe_connection(const EndpointProbe &c,const string &route){
 backend=c.engine;base=c.url;mode=route;
 if(connection)curl_easy_cleanup(connection);
 connection=curl_easy_init();
 if(state)json_object_put(state);
 state=json_object_new_object();put(state,"mode",route);put(state,"server",base);
 put(state,"status","running");phase("route");
}
static bool probe_failed(const exception &e){
 if(cancelled())return false;
 if(dynamic_cast<const RateLimited*>(&e)&&cooldown_remaining()==0)return false;
 cerr<<stamp()<<" ["<<mode<<"/route] "<<backend<<" "<<base<<": "<<e.what()<<'\n';
 return true;
}
// Discover candidates over the requested route; no hard-coded Cloudflare priority.
// Small sequential probes avoid different operators competing for the same link.
static void auto_endpoint(const string &selected){
 const vector<pair<string,string>> candidates={{"cloudflare","https://speed.cloudflare.com"},{"librespeed","https://fast.kabi.tk"},{"librespeed","https://lt1.backend.librespeed.org"},{"librespeed","https://speedtest.kamilszczepanski.com"},{"librespeed","https://fra.speedtest.clouvider.net/backend"},{"librespeed","https://amsspeed.sharktech.net/backend"},{"librespeed","https://speedtest.cesnet.cz/backend"},{"librespeed","https://librespeed.turris.cz/backend"},{"librespeed","https://finew.openspeed.org/backend437"},{"librespeed","https://de4.backend.librespeed.org"}};
 const vector<string> routes=selected=="compare"?vector<string>{"direct","vpn"}:vector<string>{selected};
 vector<EndpointProbe> reachable;
 bool eligible=false;
 const auto selection_start=Clock::now();
 for(const auto &candidate:candidates){
  EndpointProbe c{candidate.first,candidate.second};
  backend=c.engine;base=c.url;if(cooldown_remaining()>0)continue;
  eligible=true;bool ok=true;
  for(const auto &route:routes){
   probe_connection(c,route);
   try{
    const string ping=backend=="cloudflare"?base+"/__down?bytes=0":base+"/empty.php";
    request(bust(ping),false,0,false,2500);
    auto warm=request(bust(ping),false,0,false,2500);
    c.latency=max(c.latency,warm.ms);
   }catch(const exception &e){if(!probe_failed(e))throw;ok=false;break;}
  }
  if(ok)reachable.push_back(c);
 }
 if(reachable.empty())throw runtime_error(eligible?"No reachable HTTPS test endpoint. Check local routes or select a server.":"All test operators are cooling down. Try again after the indicated pause.");
 stable_sort(reachable.begin(),reachable.end(),[](const EndpointProbe &a,const EndpointProbe &b){return a.latency<b.latency;});
 // At most nine independent operators, 6 MB payload each per route (4 MB download, 2 MB upload).
 // The soft time budget applies after at least one valid candidate, so slow links still get a result.
 vector<string> checked;
 EndpointProbe best;bool found=false;
 for(auto c:reachable){
  backend=c.engine;base=c.url;const auto key=cooldown_key(base);
  if(cooldown_remaining()>0||find(checked.begin(),checked.end(),key)!=checked.end())continue;
  if(found&&checked.size()>=3&&elapsed(selection_start)>=40.0)break;
  c.score=numeric_limits<double>::max();c.down=c.score;c.up=c.score;
  bool ok=true;
  for(const auto &route:routes){
   probe_connection(c,route);
   try{
    const string dl=backend=="cloudflare"?base+"/__down?bytes=4000000":base+"/garbage.php?ckSize=4";
    const string ul=backend=="cloudflare"?base+"/__up":base+"/empty.php";
    const auto d=request(bust(dl),false,0,false,5000);
    if(d.bytes<4000000||d.bytes>5000000)throw runtime_error("Invalid download probe size");
    const auto u=request(bust(ul),false,2000000,false,5000);
    const auto score=endpoint_score(d.mbit,u.mbit,c.latency);
    if(score<=0)throw runtime_error("Invalid throughput probe");
    c.score=min(c.score,score);c.down=min(c.down,d.mbit);c.up=min(c.up,u.mbit);
   }catch(const exception &e){if(!probe_failed(e))throw;ok=false;break;}
  }
  if(!ok)continue;
  checked.push_back(key);
  if(!found||c.score>best.score){best=c;found=true;}
 }
 if(!found)throw runtime_error("No test endpoint completed both throughput probes. Select a server manually or try again.");
 backend=best.engine;base=best.url;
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
int main(int argc,char **argv){bool detach=argc>1&&string(argv[1])=="--detach";if(detach){--argc;++argv;}if(argc==2&&string(argv[1])=="--selftest"){if(cooldown_key("https://fra.speedtest.clouvider.net/backend")!="clouvider"||cooldown_key("https://ams.speedtest.clouvider.net/backend")!="clouvider"||cooldown_key("https://speed.cloudflare.com")!="cloudflare"||cooldown_key("https://speedtest.cesnet.cz/backend")!="cesnet"||endpoint_score(200,200,140)<=endpoint_score(200,50,20)||endpoint_score(0,200,20)!=0||median({1,5,3,7})!=4||jitter({10,12,16})!=3||value_line("a=1\nip=foo\n","ip=")!="foo")return 1;cout<<"selftest OK\n";return 0;}
 if(argc!=7){cerr<<"usage: speedtest-ng-plus MODE BACKEND HTTPS_BASE PORT RUNTIME HISTORY\n";return 2;}string selected=argv[1];backend=argv[2];base=argv[3];string port=argv[4];dir=argv[5];history=argv[6];if(const char *a=getenv("SPEEDTEST_PROXY_AUTH"))auth=a;while(!base.empty()&&base.back()=='/')base.pop_back();if((selected!="direct"&&selected!="vpn"&&selected!="compare")||(backend!="cloudflare"&&backend!="librespeed"&&backend!="auto")||base.rfind("https://",0)!=0||base.find_first_of("?#@\r\n\t ")!=string::npos||port.empty()||port.find_first_not_of("0123456789")!=string::npos||port.size()>5||stoi(port)<1||stoi(port)>65535)return 2;proxy="socks5h://127.0.0.1:"+port;
 if(const char *d=getenv("SPEEDTEST_DIRECT_PORT")){string v=d;if(v.empty()||v.size()>5||v.find_first_not_of("0123456789")!=string::npos||stoi(v)<1||stoi(v)>65535)return 2;direct_proxy="socks5h://127.0.0.1:"+v;}
 umask(0077);if(detach){int r=detach_worker();if(r!=0)return r>0?0:2;}curl_global_init(CURL_GLOBAL_DEFAULT);int rc=0;
 try {
  mode=selected;stage="route";const bool automatic_selection=backend=="auto";check_cooldown();
  if(automatic_selection)auto_endpoint(selected);
  if(selected=="compare"){
   string a,b,directError;
   try{a=run("direct");record();}catch(const RateLimited &){throw;}catch(const exception&e){if(cancelled())throw;directError=e.what();put(state,"error",directError);put(state,"status","error");record();publish();}
   b=run("vpn");
   if(!a.empty()&&a==b)put(state,"warning","Same exit IP: VPN route not confirmed");
   else if(!directError.empty())put(state,"warning","DIRECT failed: "+directError+"; VPN route not independently compared");
   record();publish();
  }else{
   for(;;){
    try{run(selected);break;}
    catch(const RateLimited &e){
     if(!automatic_selection||cancelled()||cooldown_remaining()==0)throw;
     cerr<<stamp()<<" ["<<mode<<"/"<<stage<<"] "<<base<<": "<<e.what()<<"; selecting another independent server\n";
     // Each rejected operator is now cooling down; restart both phases on a new endpoint.
     auto_endpoint(selected);
    }
   }
   record();
  }
 }catch(const exception&e){if(!cancelled())cerr<<stamp()<<" ["<<mode<<"/"<<stage<<"] "<<e.what()<<'\n';if(!state)state=json_object_new_object();put(state,"error",e.what());put(state,"status",cancelled()?"cancelled":"error");try{publish();}catch(...){}rc=1;}
 if(connection)curl_easy_cleanup(connection);
 if(state)json_object_put(state);
 curl_global_cleanup();return rc;
}
