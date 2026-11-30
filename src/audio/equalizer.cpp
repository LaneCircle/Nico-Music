#include "equalizer.hpp"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace eq {
static const Preset* find(const std::string& id) {
    for (const auto& p : presets) if (p.id == id) return &p;
    return nullptr;
}

const Curve* Settings::active() const {
    if (mode == "custom") return &custom;
    const auto* p = find(mode);
    return p ? &p->curve : nullptr;
}

static Curve readCurve(std::istream& in) {
    Curve curve;
    for (auto& value : curve) {
        if (!(in >> value) || !std::isfinite(value) || std::abs(value) > 20 ||
            std::abs(value * 10 - std::round(value * 10)) > 1e-8)
            throw std::runtime_error("需要前级和 10 个频段的增益（−20 至 +20 dB，最多一位小数）");
    }
    return curve;
}

Settings Settings::changed(const std::string& args) const {
    std::istringstream in(args);
    in.imbue(std::locale::classic());
    Settings next = *this;
    if (!(in >> next.mode) || (next.mode != "off" && next.mode != "custom" && !find(next.mode)))
        throw std::runtime_error("未知的均衡器预设");
    if (next.mode == "custom" && !(in >> std::ws).eof()) next.custom = readCurve(in);
    if (!(in >> std::ws).eof()) throw std::runtime_error("均衡器参数过多");
    return next;
}

std::string values(const Curve& curve, char separator) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(1);
    for (size_t i = 0; i < curve.size(); ++i) {
        if (i) out << separator;
        out << curve[i];
    }
    return out.str();
}

Settings load(const std::filesystem::path& path) {
    std::error_code ec;
    if (std::filesystem::file_size(path, ec) > 512 || ec) return {};
    std::ifstream in(path);
    in.imbue(std::locale::classic());
    try {
        std::string mode;
        if (!(in >> mode)) return {};
        auto state = Settings{}.changed(mode);
        state.custom = readCurve(in);
        if ((in >> std::ws).eof()) return state;
    } catch (const std::runtime_error&) { /* Damaged preference must not prevent startup. */ }
    return {};
}

void save(const std::filesystem::path& path, const Settings& state) {
    std::filesystem::create_directories(path.parent_path());
    auto tmp = path;
    tmp += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << state.mode << ' ' << values(state.custom) << '\n';
    out.close();
    if (!out || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        throw std::runtime_error("均衡器设置无法保存，请检查数据目录权限");
    }
}

std::string filter(const Curve& curve) {
    // VLC single-pass presets include a 0.25 input factor; +12 dB is nominal unity,
    // not an instruction to quadruple the volume. Flat at nominal unity needs no DSP.
    const double trim = curve[0] - 12;
    if (curve == presets[0].curve) return {};
    std::ostringstream graph;
    graph.imbue(std::locale::classic());
    graph << std::fixed << std::setprecision(1);
    // One FIR curve, not 10 cascaded wide peaks (12/14/16 kHz would compound).
    // firequalizer evaluates only through Nyquist, also for low-rate sources.
    graph << "@nicomusic-eq:lavfi=[firequalizer=scale=loglog:delay=0.06:zero_phase=on:gain_entry='";
    for (size_t i = 0; i < frequencies.size(); ++i) {
        if (i) graph << ';';
        // FFmpeg's logarithmic x-axis uses log2(f / 20 Hz) for table lookup.
        graph << "entry(" << std::setprecision(6) << std::log2(frequencies[i] / 20.0) << ','
              << std::setprecision(1) << curve[i + 1] + trim << ')';
    }
    graph << "'";
    if (trim + *std::max_element(curve.begin() + 1, curve.end()) > 0)
        graph << ",alimiter=limit=1:level=0:latency=1";
    graph << ']';
    return graph.str();
}
}
