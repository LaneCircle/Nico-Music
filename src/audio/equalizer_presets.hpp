// Official VLC 3.0.21 preset data (rounded numerical zeros, Chinese labels added).
// https://github.com/videolan/vlc/blob/3.0.21/modules/audio_filter/equalizer_presets.h
// Copyright (C) 2004 VLC authors and VideoLAN. SPDX-License-Identifier: LGPL-2.1-or-later
// See third_party/vlc/COPYING.LIB.txt.
#pragma once
#include <array>

namespace eq {
inline constexpr std::array<int, 10> frequencies{60, 170, 310, 600, 1000, 3000, 6000, 12000, 14000, 16000};
// VLC dB scale: preamp followed by the ten bands, in frequency order.
using Curve = std::array<double, 1 + frequencies.size()>;
struct Preset { const char* id; const char* label; Curve curve; };
inline constexpr Preset presets[]{
    {"flat", "平直", {12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
    {"classical", "古典", {12, 0, 0, 0, 0, 0, 0, -7.2, -7.2, -7.2, -9.6}},
    {"club", "俱乐部", {6, 0, 0, 8, 5.6, 5.6, 5.6, 3.2, 0, 0, 0}},
    {"dance", "舞曲", {5, 9.6, 7.2, 2.4, 0, 0, -5.6, -7.2, -7.2, 0, 0}},
    {"fullbass", "重低音", {5, -8, 9.6, 9.6, 5.6, 1.6, -4, -8, -10.4, -11.2, -11.2}},
    {"fullbasstreble", "低音与高音", {4, 7.2, 5.6, 0, -7.2, -4.8, 1.6, 8, 11.2, 12, 12}},
    {"fulltreble", "高音增强", {3, -9.6, -9.6, -9.6, -4, 2.4, 11.2, 16, 16, 16, 16.8}},
    {"headphones", "耳机", {4, 4.8, 11.2, 5.6, -3.2, -2.4, 1.6, 4.8, 9.6, 12.8, 14.4}},
    {"largehall", "大厅", {5, 10.4, 10.4, 5.6, 5.6, 0, -4.8, -4.8, -4.8, 0, 0}},
    {"live", "现场", {7, -4.8, 0, 4, 5.6, 5.6, 5.6, 4, 2.4, 2.4, 2.4}},
    {"party", "派对", {6, 7.2, 7.2, 0, 0, 0, 0, 0, 0, 7.2, 7.2}},
    {"pop", "流行", {6, -1.6, 4.8, 7.2, 8, 5.6, 0, -2.4, -2.4, -1.6, -1.6}},
    {"reggae", "雷鬼", {8, 0, 0, 0, -5.6, 0, 6.4, 6.4, 0, 0, 0}},
    {"rock", "摇滚", {5, 8, 4.8, -5.6, -8, -3.2, 4, 8.8, 11.2, 11.2, 11.2}},
    {"ska", "斯卡", {6, -2.4, -4.8, -4, 0, 4, 5.6, 8.8, 9.6, 11.2, 9.6}},
    {"soft", "柔和", {5, 4.8, 1.6, 0, -2.4, 0, 4, 8, 9.6, 11.2, 12}},
    {"softrock", "轻摇滚", {7, 4, 4, 2.4, 0, -4, -5.6, -3.2, 0, 2.4, 8.8}},
    {"techno", "电子舞曲", {5, 8, 5.6, 0, -5.6, -4.8, 0, 8, 9.6, 9.6, 8.8}},
};
}
