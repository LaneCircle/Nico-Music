#pragma once
#include "equalizer_presets.hpp"
#include <filesystem>
#include <string>

namespace eq {
struct Settings {
    std::string mode = "off";
    Curve custom = presets[0].curve;
    const Curve* active() const;
    // "off", preset ID, "custom", or "custom <preamp dB> <10 band gains in dB>".
    Settings changed(const std::string& args) const;
};
Settings load(const std::filesystem::path& path);
void save(const std::filesystem::path& path, const Settings& state);
std::string values(const Curve& curve, char separator = ' ');
std::string filter(const Curve& curve);
}
