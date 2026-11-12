#include <cassert>
#include <iostream>
#include <thread>
#include <atomic>
#include "/Users/yuzhang/SavvyCAN-BlueV8/utils/lfqueue.h"
int main(){
 {LFQueue<int> q; assert(!q.setSize(-1)); assert(q.setSize(4000)); int n=0;while(auto p=q.get()){*p=n++;q.queue();} assert(n==3999);for(int i=0;i<n;i++){assert(q.peek()&&*q.peek()==i);q.dequeue();}assert(!q.peek());std::cout<<"capacity_4000=3999 FIFO=PASS\n";}
 {LFQueue<int> q;q.setSize(4);for(int i=0;i<3;i++){*q.get()=i;q.queue();}assert(!q.get());assert(q.peek());q.queue();assert(!q.peek());std::cout<<"full_queue_unconditional_commit=REPRODUCED apparent_empty\n";}
 {LFQueue<int> q;q.setSize(4);*q.get()=17;q.queue();auto pending=q.get();*pending=99;q.flush();q.queue();assert(q.peek()&&*q.peek()==17);std::cout<<"flush_between_get_and_queue=REPRODUCED stale_17_instead_of_99\n";}
 {LFQueue<int> q;q.setSize(128);std::atomic<bool> fail{false};const int N=1000000;std::thread r([&]{for(int i=0;i<N;i++){int* p;while(!(p=q.peek()))std::this_thread::yield();if(*p!=i)fail=true;q.dequeue();}});for(int i=0;i<N;i++){int* p;while(!(p=q.get()))std::this_thread::yield();*p=i;q.queue();}r.join();assert(!fail);assert(!q.peek());std::cout<<"spsc_one_million=PASS (atomic stubs, not Qt runtime)\n";}
}
