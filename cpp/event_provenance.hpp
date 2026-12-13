#pragma once
#include <algorithm>
#include <cstdint>

namespace rdc::event {
enum class Match : uint8_t { no, yes, uncertain };
// Only a transition into the reference winner at this exact event is new evidence.
// Equal writes do not transfer ownership. An interrupted/unverified chain is unknown.
inline uint32_t witness(uint32_t owner, Match before, Match after, uint32_t eid){
    if(after!=Match::yes)return 0;
    if(before==Match::no)return eid;
    return before==Match::yes?owner:0;
}
struct Pixel {uint32_t key,z;};
static_assert(sizeof(Pixel)==8);
inline bool sameLocalDepth(Pixel a,Pixel b){
    return (a.key>>7)&&(b.key>>7)&&a.z==b.z&&(a.key&127)==(b.key&127);
}
inline bool sameCluster(const uint32_t* a,const uint32_t* b,uint32_t words){
    return std::equal(a,a+words,b);
}
}
