#include "../src/vpn-adaptive.h"
#include <cassert>
int main(){
 VpnAdaptive dl(6);
 assert(dl.limit==2);
 dl.launched(2);
 dl.observe(1.0,1000000,0,false,2);
 assert(dl.limit==3&&dl.increases==1);
 dl.observe(2.0,1100000,0,false,3);
 assert(dl.limit==2&&dl.reductions==1);
 dl.failure(2.1);assert(dl.limit==1);
 dl.observe(3.0,3000000,0,false,1);assert(dl.limit==1);
 dl.observe(5.0,5000000,0,false,1);assert(dl.limit==2);
 VpnAdaptive up(4);
 up.observe(1,1000000,0,true,2);assert(up.limit==2);
 up.observe(2,2000000,1,true,2);assert(up.limit==3);
 up.observe(3,4000000,2,true,3);assert(up.limit==4);
 up.launched(4);assert(up.peak==4);
 up.failure(3.1);assert(up.limit==3);
}
