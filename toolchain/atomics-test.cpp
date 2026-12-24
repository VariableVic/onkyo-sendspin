#include <atomic>
#include <cstdint>
#include <cstdio>
#include <thread>
std::atomic<uint64_t> a{0}; std::atomic<int> b{0}; std::atomic<bool> c{false}; std::atomic<uint8_t> d{0};
int main(){auto f=[]{for(int i=0;i<200000;i++){a+=3;b++;d++;uint64_t x=a;a.compare_exchange_weak(x,x+1);a--;}};
std::thread t(f),u(f);t.join();u.join();c=true;printf("b=%d d=%d\n",(int)b,(int)d);}
