#pragma once
#include <algorithm>
#include <array>
#include <cmath>

// The API's soft-log frequency axis, in Hz (the original 48 kHz/4096 grid).
namespace focus {
constexpr int bands = 128, broad = 3, groupSize = 16;
inline double edge(int i) {
    return (3+std::lround(40*std::expm1(std::log1p(1536./40)*i/bands))) * (48000./4096);
}
inline int level(double power, int index) {
    double floor = index<broad ? 68+5*index : 64;
    return int(std::lround(100*std::clamp((10*std::log10(1e-12+power)+floor)/62.,0.,1.)));
}
struct Frame {
    std::array<int,broad> levels{};
    std::array<int,bands> spectrum{};
};
}
