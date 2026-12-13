#pragma once
#include <charconv>
#include <cstdint>
#include <string_view>
#include <unordered_map>

namespace rdc {
// Event 0 is not a drawing event. Never substitute an instance or cluster ID.
inline uint32_t batchEvent(std::string_view stem, std::string_view prefix) {
    if (!stem.starts_with(prefix)) return 0;
    stem.remove_prefix(prefix.size());
    uint32_t event{};
    auto end=stem.data()+stem.size();
    auto [ptr,ec]=std::from_chars(stem.data(),end,event);
    return ec==std::errc{} && ptr==end && event!=UINT32_MAX ? event : 0;
}
class DrawOwners {
    struct Claim { uint32_t instance, event; };
    std::unordered_map<uint32_t,Claim> rows;
public:
    void observe(uint32_t key,uint32_t instance,uint32_t event) {
        if (!(key>>7) || instance==UINT32_MAX || !event) return;
        auto [it,added]=rows.try_emplace(key,Claim{instance,event});
        if (!added && (it->second.event!=event || it->second.instance!=instance))
            it->second.event=0; // Conflicting claims remain unknown, independent of file order.
    }
    uint32_t lookup(uint32_t key,uint32_t instance) const {
        auto it=rows.find(key);
        return it!=rows.end() && it->second.instance==instance ? it->second.event : 0;
    }
    void clear() { rows.clear(); }
};
}
