// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <algorithm>
#include <cstdint>

// Adapt during the real measurement only. No probes and no artificial rate boost.
// Existing sockets drain naturally when the concurrency limit is reduced.
struct VpnAdaptive {
 const int ceiling;
 int limit=2, peak=0, increases=0, reductions=0;
 double sample_at=0, hold_until=0, reference=0;
 std::int64_t sample_bytes=0;
 int sample_completed=0;
 explicit VpnAdaptive(int max_streams):ceiling(max_streams){}
 void failure(double now){
  if(limit>1){--limit;++reductions;}
  hold_until=now+2.0;reference=0;
 }
 void observe(double now,std::int64_t bytes,int completed,bool upload,int active){
  const double dt=now-sample_at;
  if(dt<1.0)return;
  const double rate=static_cast<double>(std::max<std::int64_t>(0,bytes-sample_bytes))/dt;
  const bool acknowledged=completed>sample_completed;
  sample_at=now;sample_bytes=bytes;sample_completed=completed;
  if(now<hold_until)return;
  if(reference>0&&active>=limit&&rate<reference*0.85){
   failure(now);return;
  }
  reference=0;
  if(limit<ceiling&&rate>=262144.0&&(!upload||acknowledged)&&active>=limit-1){
   reference=rate;++limit;++increases;hold_until=now+1.0;
  }
 }
 void launched(int active){peak=std::max(peak,active);}
};
