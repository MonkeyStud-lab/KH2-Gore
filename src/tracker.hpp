#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
namespace kh2gore {
struct Identity {std::uintptr_t actor,stats,row; unsigned serial; bool operator==(const Identity&) const = default;};
struct Change {unsigned short id;bool hit,death;};
class HealthTracker {
    struct Seen {Identity key{};int hp{};unsigned tick{};unsigned short id{};};
    std::array<Seen,128> seen{};
    unsigned short sequence{};
public:
    Change observe(Identity key,int hp,unsigned tick) {
        auto entry=std::find_if(seen.begin(),seen.end(),[&](auto& e){return e.key==key;});
        if(entry==seen.end()) entry=std::min_element(seen.begin(),seen.end(),[&](auto& a,auto& b){
            if(!a.id || !b.id) return !a.id && b.id;
            return tick-a.tick>tick-b.tick;
        });
        if(!entry->id || entry->key!=key || tick-entry->tick>2 || (entry->hp==0 && hp>0)) {
            if(!++sequence) ++sequence;
            *entry={key,hp,tick,sequence};
            return {sequence,false,false};
        }
        const bool hit=entry->hp>hp;
        entry->hp=hp;entry->tick=tick;
        return {entry->id,hit,hit && hp==0};
    }
};
}
