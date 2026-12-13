#pragma once
#include <array>
#include <cstdint>
#include <string_view>

namespace rdc {
struct CaptureLayout {
    const char *profile;
    std::array<uint8_t,16> hash;
    uint32_t clusterSlot, clusterWords, primitiveFloat4s;
};
inline constexpr CaptureLayout gowLayout{"gow-nanite-v1",
    {0x05,0x2a,0xbe,0xe8,0x6e,0x25,0x8a,0xf8,0x7d,0xec,0x7c,0x88,0x83,0xf9,0xc1,0xf5},10,2,45};
inline constexpr CaptureLayout pbzLayout{"pbz-nanite-v1",
    {0x50,0x7d,0xd7,0x2d,0xc0,0x82,0x83,0xae,0x66,0x86,0x2b,0x9f,0xec,0x8c,0xcb,0xe6},9,3,44};
inline const CaptureLayout *layoutFor(std::string_view profile) {
    for (auto p : {&gowLayout, &pbzLayout}) if (profile == p->profile) return p;
    return nullptr;
}
} // namespace rdc
