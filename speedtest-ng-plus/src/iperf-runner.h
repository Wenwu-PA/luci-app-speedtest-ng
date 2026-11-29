// SPDX-License-Identifier: GPL-3.0-only
// Included after the HTTP engine's state and reporting helpers.
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <memory>
#include <sstream>

static const vector<string> iperf_servers={"iperf3://spbst.st.mtsws.net:3333","iperf3://st.spb.ertelecom.ru:5203","iperf3://st.spb.ertelecom.ru:5204","iperf3://st.spb.ertelecom.ru:5206","iperf3://st.spb.ertelecom.ru:5209"};
static const vector<string> vpn_iperf_servers={"iperf3://iperf.fegis.nu:5201","iperf3://spd-plsrv.hostkey.com:5201","iperf3://fra.speedtest.clouvider.net:5201","iperf3://ams.speedtest.clouvider.net:5201","iperf3://iperf3-vie-at.alwyzon.net:5201"};
static bool known_iperf(const string &url,const string &route){
 const auto &list=route=="vpn"?vpn_iperf_servers:iperf_servers;
 return find(list.begin(),list.end(),url)!=list.end();
}
struct IperfError : runtime_error {using runtime_error::runtime_error;};
class TestProcess {
 pid_t pid=-1; int fd=-1; bool finished=false; int status=0;
 public:
 explicit TestProcess(const vector<string>& args){
  int p[2];if(pipe2(p,O_CLOEXEC)!=0)throw IperfError("iPerf3: cannot create process pipe");
  vector<char*> av;for(const auto &s:args)av.push_back(const_cast<char*>(s.c_str()));av.push_back(nullptr);
  const pid_t parent=getpid();
  pid=fork();
  if(pid==0){
   close(p[0]);
   if(setpgid(0,0)!=0||prctl(PR_SET_PDEATHSIG,SIGTERM)!=0||getppid()!=parent)_exit(126);
   if(dup2(p[1],STDOUT_FILENO)<0||dup2(p[1],STDERR_FILENO)<0)_exit(126);
   close(p[1]);close(9);
   execvp(av[0],av.data());_exit(127);
  }
  close(p[1]);
  if(pid<0){close(p[0]);throw IperfError("iPerf3: cannot start process");}
  (void)setpgid(pid,pid);fd=p[0];
  if(fcntl(fd,F_SETFL,O_NONBLOCK)<0){terminate();close(fd);fd=-1;throw IperfError("iPerf3: cannot configure process pipe");}
 }
 TestProcess(const TestProcess&)=delete;
 TestProcess& operator=(const TestProcess&)=delete;
 ~TestProcess(){terminate();if(fd>=0)close(fd);}
 void terminate(){
  if(pid<=0)return;
  // Kill the relay's forked TCP handlers as well as the listener.
  if(!finished){kill(-pid,SIGKILL);kill(pid,SIGKILL);while(waitpid(pid,&status,0)<0&&errno==EINTR){}finished=true;}
  // If the listener already exited, remaining children may still own its pipe.
  else if(fd>=0) {kill(-pid,SIGKILL);}
 }
 bool done(){
  if(finished)return true;
  const auto r=waitpid(pid,&status,WNOHANG);
  if(r==pid){finished=true;return true;}
  if(r<0&&errno!=EINTR)throw IperfError("iPerf3: waitpid failed");
  return false;
 }
 bool ok()const{return finished&&WIFEXITED(status)&&WEXITSTATUS(status)==0;}
 string read_output(){
  string out;char buf[8192];
  while(out.size()<262144){
   const auto n=read(fd,buf,sizeof buf);
   if(n>0){out.append(buf,static_cast<size_t>(n));continue;}
   if(n<0&&errno==EINTR)continue;
   if(n<0&&errno!=EAGAIN&&errno!=EWOULDBLOCK)throw IperfError("iPerf3: process pipe read failed");
   break;
  }
  return out;
 }
 void wait_output(int ms){pollfd p{fd,POLLIN,0};(void)poll(&p,1,ms);}
};
static json_object *member(json_object *o,const char *k){
 json_object *v=nullptr;return o&&json_object_object_get_ex(o,k,&v)?v:nullptr;
}
static double numeric(json_object *o,const char *k){
 auto *v=member(o,k);if(!v||(!json_object_is_type(v,json_type_double)&&!json_object_is_type(v,json_type_int)))return -1;
 const double n=json_object_get_double(v);return isfinite(n)?n:-1;
}
static string json_string(json_object *o,const char *k){
 auto *v=member(o,k);return v&&json_object_is_type(v,json_type_string)?json_object_get_string(v):"";
}
// Server-side metadata is optional. Never substitute the loopback relay IP.
static void iperf_remote_ip(json_object *o){
 auto *connected=member(member(o,"start"),"connected");
 if(!connected||!json_object_is_type(connected,json_type_array))return;
 string observed;
 for(size_t i=0;i<json_object_array_length(connected);++i){
  auto ip=json_string(json_object_array_get_idx(connected,i),"remote_host");
  unsigned char addr[16];char normalized[INET6_ADDRSTRLEN];
  int family=inet_pton(AF_INET,ip.c_str(),addr)==1?AF_INET:inet_pton(AF_INET6,ip.c_str(),addr)==1?AF_INET6:0;
  if(!family||!inet_ntop(family,addr,normalized,sizeof normalized))return;
  if((family==AF_INET&&(addr[0]==127||addr[0]==0))||(family==AF_INET6&&(ip=="::1"||ip=="::")))return;
  if(!observed.empty()&&observed!=normalized)return;
  observed=normalized;
 }
 if(!observed.empty()){put(state,"exit_ip",observed);put(state,"exit_ip_source","iperf_server");}
}
static void iperf_tcp_stats(json_object *end){
 // Reverse-mode sender is the remote server; its RTT is to the DIRECT
 // outbound socket, unlike client-side TCP_INFO on the loopback relay.
 auto *streams=member(end,"streams");
 vector<double> rtts;
 if(streams&&json_object_is_type(streams,json_type_array)){
  for(size_t i=0;i<json_object_array_length(streams);++i){
   const double us=numeric(member(json_object_array_get_idx(streams,i),"sender"),"mean_rtt");
   if(us>0)rtts.push_back(us/1000);
  }
 }
 if(!rtts.empty()){num(state,"tcp_loaded_rtt_ms",median(rtts));num(state,"ping_ms",median(rtts));put(state,"latency_type","tcp_loaded");}
 const double retries=numeric(member(end,"sum_sent"),"retransmits");
 if(retries>=0)num(state,"download_retransmits",retries);
}
static string iperf_help(){
 TestProcess proc({"iperf3","--help"});string output;auto start=Clock::now();
 while(!proc.done()){
  if(cancelled())throw runtime_error("Cancelled");
  output+=proc.read_output();if(output.size()>262144||elapsed(start)>3)throw IperfError("iPerf3: local executable not responding");
  proc.wait_output(50);
 }
 output+=proc.read_output();
 if(!proc.ok())throw IperfError("iPerf3: executable unavailable");
 return output;
}
static string start_relay_port(TestProcess &relay){
 string output;const auto start=Clock::now();const string marker="listening on AF=2 127.0.0.1:";
 while(elapsed(start)<3){
  if(cancelled())throw runtime_error("Cancelled");
  output+=relay.read_output();
  auto at=output.find(marker);
  if(at!=string::npos){
   at+=marker.size();auto end=output.find_first_not_of("0123456789",at);
   if(end!=string::npos&&end>at){
    string port=output.substr(at,end-at);
    if(port.size()<=5&&stoi(port)>0&&stoi(port)<=65535)return port;
   }
  }
  if(relay.done()||output.size()>65536)break;
  relay.wait_output(50);
 }
 throw IperfError("iPerf3: SOCKS TCP relay failed to start: "+output.substr(0,1024));
}
// iPerf3 negotiates -P once per session. Choose a bounded starting
// concurrency from prior complete results for this endpoint and direction.
static int iperf_stream_count(bool upload){
 if(mode!="vpn")return 4;
 unique_ptr<json_object,decltype(&json_object_put)> records(json_object_from_file(history.c_str()),json_object_put);
 if(!records||!json_object_is_type(records.get(),json_type_array))return 4;
 for(size_t i=json_object_array_length(records.get());i>0;--i){
  auto *row=json_object_array_get_idx(records.get(),i-1);
  if(json_string(row,"mode")!="vpn"||json_string(row,"backend")!="iperf3"||json_string(row,"server")!=base||json_string(row,"status")!="done")continue;
  // Do not reuse results of a different exit, or guess an unreported exit.
  const string current=json_string(state,"exit_ip");
  if(current.empty()||current!=json_string(row,"exit_ip"))return 4;
  const double rate=numeric(row,upload?"upload_mbit":"download_mbit");
  if(rate>0)return rate<25?2:rate>=100?6:4;
 }
 return 4;
}
static void iperf_phase(const string &host,const string &port,bool upload,bool streaming,TestProcess *relay){
 phase(upload?"upload":"download");
 num(state,"target_seconds",measurement_seconds);
 const int streams=iperf_stream_count(upload);
 num(state,upload?"upload_streams":"download_streams",streams);
 vector<string> args={"iperf3","-c",host,"-p",port,"-P",to_string(streams),"-t","10","-i","1","--connect-timeout",mode=="vpn"?"8000":"3000","--forceflush","--get-server-output",streaming?"--json-stream":"-J"};
 if(!upload)args.push_back("-R");
 TestProcess proc(args);
 string output,error;double bytes=-1,seconds=-1;const auto started=Clock::now();
 // Older iperf3 emits only final JSON; conservatively never restart a phase
 // that may have transferred data. OpenWrt 24.10 ships streaming-capable 3.17+.
 if(!streaming&&!upload)download_started=true;
 auto consume=[&](const string &line){
  unique_ptr<json_object,decltype(&json_object_put)> obj(json_tokener_parse(line.c_str()),json_object_put);
  if(!obj){if(!line.empty())error=line.substr(0,512);return;}
  auto *o=obj.get();
  const auto event=json_string(o,"event");
  auto *data=member(o,"data");
  if(event=="start"){if(!upload)download_started=true;return;}
  if(event=="interval"){
   auto *sum=member(data,"sum");const double rate=numeric(sum,"bits_per_second");
   if(!upload&&numeric(sum,"bytes")>0)download_started=true;
   if(rate>=0){num(state,"live_mbit",rate/1e6);publish();}
   return;
  }
  if(event=="server_output_json"){iperf_remote_ip(data);if(!upload)iperf_tcp_stats(member(data,"end"));publish();return;}
  if(event=="error"){error=json_string(data,"error");if(error.empty())error="remote test error";return;}
  if(event=="end"||!streaming){
   auto *end=streaming?data:member(o,"end");
   if(!streaming){auto *remote=member(o,"server_output_json");iperf_remote_ip(remote);if(!upload)iperf_tcp_stats(member(remote,"end"));}
   if(!upload)iperf_tcp_stats(end);
   auto *sum=member(end,"sum_received");
   const double n=numeric(sum,"bytes"),t=numeric(sum,"seconds");
   if(n>0&&t>0){bytes=n;seconds=t;}
   const auto msg=json_string(o,"error");if(!msg.empty())error=msg;
  }
 };
 auto drain=[&](){
  output+=proc.read_output();
  if(output.size()>524288)throw IperfError("iPerf3: excessive output");
  if(streaming){
   size_t e;
   while((e=output.find('\n'))!=string::npos){consume(output.substr(0,e));output.erase(0,e+1);}
  }
  if(relay){
   const string diagnostic=relay->read_output();
   if(!diagnostic.empty()){
    istringstream lines(diagnostic);string line;
    while(getline(lines,line))if(line.find(" E ")!=string::npos||line.find(" F ")!=string::npos)cerr<<stamp()<<" ["<<mode<<"/relay] "<<line.substr(0,512)<<'\n';
   }
   if(relay->done())throw IperfError("iPerf3: SOCKS relay closed: "+diagnostic.substr(0,512));
  }
 };
 while(!proc.done()){
  if(cancelled())throw runtime_error("Cancelled");
  if(elapsed(started)>25)throw IperfError("iPerf3: transfer timed out");
  drain();proc.wait_output(100);
 }
 drain();if(!output.empty())consume(output);
 if(!proc.ok()||bytes<=0||seconds<=0)throw IperfError("iPerf3: "+(error.empty()?string("no valid receiver result"):error.substr(0,512)));
 if(!upload)download_started=true;
 const double rate=bytes*8/seconds/1e6;
 if(!isfinite(rate)||rate<=0)throw IperfError("iPerf3: invalid receiver result");
 num(state,upload?"upload_mbit":"download_mbit",rate);
 num(state,upload?"upload_bytes":"download_bytes",bytes);
 num(state,upload?"upload_seconds":"download_seconds",seconds);
 num(state,"live_mbit",rate);publish();
}
// After throughput testing, connect to the actual iPerf endpoint. SOCKS
// connection establishment includes the remote TCP handshake and proxy setup;
// it is not ICMP ping or TCP_INFO on the local relay.
static void iperf_connect_latency(const string &address){
 stage="metadata";put(state,"stage",stage);publish();
 vector<double> samples;int failed=0,attempted=0;
 for(int n=0;n<3;++n){
  if(cancelled())throw runtime_error("Cancelled");
  ++attempted;
  unique_ptr<CURL,decltype(&curl_easy_cleanup)> c(curl_easy_init(),curl_easy_cleanup);
  if(!c){++failed;break;}
  auto *h=c.get();Transfer t;char detail[CURL_ERROR_SIZE]={};
  configure_request(h,t,"http://"+address,0,false,detail);
  curl_easy_setopt(h,CURLOPT_PROTOCOLS_STR,"http");
  curl_easy_setopt(h,CURLOPT_CONNECT_ONLY,1L);
  curl_easy_setopt(h,CURLOPT_FRESH_CONNECT,1L);
  curl_easy_setopt(h,CURLOPT_CONNECTTIMEOUT_MS,1200L);
  curl_easy_setopt(h,CURLOPT_TIMEOUT_MS,1200L);
  const auto begin=Clock::now();
  const auto rc=curl_easy_perform(h);
  if(cancelled())throw runtime_error("Cancelled");
  if(rc==CURLE_OK)samples.push_back(elapsed(begin)*1000);
  else {++failed;if(samples.empty()&&failed>=2)break;}
 }
 num(state,"tcp_connect_failed",failed);num(state,"tcp_connect_probes",attempted);
 if(samples.size()>=2){
  num(state,"ping_ms",median(samples));num(state,"jitter_ms",jitter(samples));
  put(state,"latency_type","tcp_connect");put(state,"jitter_type","tcp_connect");
  put(state,"latency_server",base);
 }
 publish();
}
// Auxiliary HTTPS metadata, never a bandwidth preflight.
static void iperf_metadata(){
 if(!json_string(state,"exit_ip").empty()&&json_string(state,"jitter_type")=="tcp_connect")return;
 const string saved_backend=backend,saved_base=base;
 backend="librespeed";base="https://speedtest.59telecom.ru/backend";
 put(state,"metadata_server",base);stage="metadata";put(state,"stage",stage);publish();
 if(connection)curl_easy_cleanup(connection);
 connection=curl_easy_init();
 vector<double> samples;int failed=0,attempted=0;
 try{
  if(!connection)throw runtime_error("Metadata curl init failed");
  if(json_string(state,"exit_ip").empty()){
   try{
    auto response=request(bust(libre_url("getIP")),true,0,false,1500);
    unique_ptr<json_object,decltype(&json_object_put)> obj(json_tokener_parse(response.body.c_str()),json_object_put);
    string ip=json_string(obj.get(),"processedString");if(ip.empty())ip=response.body;
    auto sep=ip.find(" - ");if(sep!=string::npos)ip.resize(sep);
    while(!ip.empty()&&isspace(static_cast<unsigned char>(ip.back())))ip.pop_back();
    unsigned char addr[16];char normalized[INET6_ADDRSTRLEN];
    const int family=inet_pton(AF_INET,ip.c_str(),addr)==1?AF_INET:inet_pton(AF_INET6,ip.c_str(),addr)==1?AF_INET6:0;
    if(family&&inet_ntop(family,addr,normalized,sizeof normalized)){put(state,"exit_ip",normalized);put(state,"exit_ip_source","direct_https");}
   }catch(const RateLimited &){throw;}catch(const exception &){if(cancelled())throw;}
  }
  for(int n=0;n<4&&json_string(state,"jitter_type")!="tcp_connect";++n){
   ++attempted;
   try{samples.push_back(request(bust(libre_url("empty")),false,0,false,1200).ms);}
   catch(const RateLimited &){++failed;throw;}
   catch(const exception &){++failed;if(cancelled())throw;if(samples.empty()&&failed>=2)break;}
  }
 }catch(const exception &e){if(!cancelled())cerr<<stamp()<<" [direct/metadata] "<<e.what()<<'\n';}
 backend=saved_backend;base=saved_base;
 if(cancelled())throw runtime_error("Cancelled");
 if(samples.size()>=2){
  num(state,"http_aux_ping_ms",median(samples));num(state,"jitter_ms",jitter(samples));put(state,"jitter_type","http_aux");
  if(numeric(state,"ping_ms")<0){num(state,"ping_ms",median(samples));put(state,"latency_type","http_aux");}
 }
 if(attempted){num(state,"failed_probes",failed);num(state,"probe_count",attempted);}
 publish();
}
static string run_iperf(const string &route){
 download_started=false;mode=route;
 if(state)json_object_put(state);
 state=json_object_new_object();put(state,"mode",mode);put(state,"backend","iperf3");put(state,"timestamp",stamp());put(state,"server",base);put(state,"status","running");
 put(state,"latency_type","unavailable");put(state,"route_transport",mode=="vpn"?"vpn_socks_tcp":direct_proxy.empty()?"native_tcp":"direct_socks_tcp");phase("route");
 if(mode=="vpn"&&!auth.empty())throw IperfError("iPerf3: authenticated SOCKS requires HTTPS mode");
 if(!known_iperf(base,mode))throw IperfError("iPerf3: unknown endpoint");
 const string address=base.substr(9);const auto colon=address.rfind(':');
 string host=address.substr(0,colon),port=address.substr(colon+1);
 const bool streaming=iperf_help().find("--json-stream")!=string::npos;
 // Only metadata, no bandwidth preflight. Failure does not bypass SOCKS.
 if(mode=="vpn"){
  const string saved_base=base;backend="cloudflare";base="https://speed.cloudflare.com";
  if(connection)curl_easy_cleanup(connection);
  connection=curl_easy_init();
  try{if(connection){auto ip=exit_ip();json_object_object_del(state,"location");put(state,"exit_ip",ip);put(state,"exit_ip_source","vpn_https");}}
  catch(const exception &){if(cancelled()){backend="iperf3";base=saved_base;throw;}}
  backend="iperf3";base=saved_base;publish();
 }
 unique_ptr<TestProcess> relay;
 const string &route_proxy=mode=="vpn"?proxy:direct_proxy;
 if(!route_proxy.empty()){
  // Use the selected local SOCKS5 inbound. Never
  // fall back to an unproxied TCP connection when this route is configured.
  const string proxy_port=route_proxy.substr(route_proxy.rfind(':')+1);
  relay=make_unique<TestProcess>(vector<string>{"socat","--experimental","-d","-d","-b","65536","-T","20","TCP4-LISTEN:0,bind=127.0.0.1,fork,max-children=8,nodelay","SOCKS5-CONNECT:127.0.0.1:"+proxy_port+":"+host+":"+port+(mode=="vpn"?",connect-timeout=8,nodelay":",connect-timeout=3,nodelay")});
  port=start_relay_port(*relay);host="127.0.0.1";
 }
 iperf_phase(host,port,false,streaming,relay.get());
 iperf_phase(host,port,true,streaming,relay.get());
 relay.reset();
 // Local SOCKS CONNECT can be acknowledged before the actual remote handshake.
 // In VPN mode retain only the remote sender RTT, when supplied by iPerf3.
 if(mode=="direct"){iperf_connect_latency(address);iperf_metadata();}
 put(state,"stage","done");put(state,"status","done");publish();
 return json_string(state,"exit_ip");
}
