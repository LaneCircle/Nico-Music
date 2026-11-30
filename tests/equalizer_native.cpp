// Render one library fixture through the production engine, without speakers.
#include "../src/library/station.hpp"

int main(int argc, char** argv) try {
    if (envPath(L"NICOMUSIC_HOME").empty() || argc != 2) return 2;
    Station station;
    auto& p = station.engine();
    const auto output = (envPath(L"NICOMUSIC_HOME") / "out.pcm").u8string();
    p.command({"set", "ao", "pcm"});
    p.command({"set", "ao-pcm-file", output.c_str()});
    p.command({"set", "ao-pcm-waveheader", "no"});
    p.command({"set", "audio-format", "s16"});
    p.command({"set", "audio-channels", "mono"});
    p.command({"set", "volume", "100"});
    p.command({"af", "add", "@fixture:lavfi=[volume=1]"});
    if (string(argv[1]) != "restore") station.setEqualizer(argv[1]);
    const auto filters = p.str("af");
    if (filters.find("@fixture") == string::npos || filters.find("@nicomusic-eq") != filters.rfind("@nicomusic-eq"))
        throw std::runtime_error("lost another filter or duplicated EQ: " + filters);
    station.play(0);
    for (int i = 0; i < 1000; ++i) {
        const auto err = station.errors();
        if (!err.empty()) throw std::runtime_error(err);
        if (station.active() < 0 && fs::exists(output)) return 0;
        Sleep(10);
    }
    throw std::runtime_error("render timed out");
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
