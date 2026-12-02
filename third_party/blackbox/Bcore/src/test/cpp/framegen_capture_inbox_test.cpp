#include "../../main/cpp/MotionBlur/FrameGenerationScheduler.h"
#include <cassert>
#include <mutex>
#include <thread>
#include <vector>
using namespace virtual_blur;
struct Capture {uint64_t timestamp=0,check=0;};
int main(){
 FrameGenCaptureInbox<Capture,8> inbox;
 assert(!inbox.pending());
 // A new capture in a recycled low slot must not overtake an older high slot.
 assert(inbox.publish(7,{10,~uint64_t(10)}));
 assert(inbox.publish(0,{11,~uint64_t(11)}));
 assert(!inbox.publish(7,{12,~uint64_t(12)}));
 std::vector<uint64_t> seen;
 inbox.drainOrdered([&](size_t,const Capture& c){seen.push_back(c.timestamp);},[](auto a,auto b){return a.timestamp<b.timestamp;});
 assert((seen==std::vector<uint64_t>{10,11}));assert(!inbox.pending());
 // Match production's reservation/reclamation lock and per-slot ownership.
 // Publication deliberately happens outside that lock, including at wrap.
 std::mutex ownership;std::array<bool,8> owned{};std::atomic<bool> done{false};
 std::thread producer([&]{
  for(uint64_t seq=1;seq<=20000;){
   size_t slot=8;
   {std::unique_lock<std::mutex> lock(ownership,std::try_to_lock);
    if(lock.owns_lock())for(size_t i=0;i<8;++i)if(!owned[i]){owned[i]=true;slot=i;break;}}
   if(slot==8){std::this_thread::yield();continue;}
   if(seq%7==0)std::this_thread::yield();
   assert(inbox.publish(slot,{seq,~seq}));++seq;
  }
  done=true;
 });
 uint64_t last=0;unsigned consumed=0;
 while(!done||inbox.pending()){
  {std::lock_guard<std::mutex> lock(ownership);
   inbox.drainOrdered([&](size_t index,const Capture& c){assert(owned[index]);assert(c.check==~c.timestamp);assert(c.timestamp>last);last=c.timestamp;++consumed;owned[index]=false;},[](auto a,auto b){return a.timestamp<b.timestamp;});}
  std::this_thread::yield();
 }
 producer.join();assert(consumed==20000&&last==20000);
 for(bool busy:owned)assert(!busy);
}
