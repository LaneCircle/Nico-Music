// Driven by focus_audio.py with the same libmpv as the desktop player.
#include "../src/library/station.hpp"
#include <thread>

int main(int argc, char** argv) try {
    if (argc!=3) return 2;
    Player player(appDir(), SourceRegistry{fs::path{}});
    player.command({"set","ao","null"});
    player.command({"set","audio-buffer","0.05"});
    player.command({"set","volume","0"});
    player.command({"loadfile",argv[1]});
    auto wait = [](auto test) {
        auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(4);
        while (!test()) {
            if (std::chrono::steady_clock::now()>deadline) throw std::runtime_error("timed out");
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    };
    focus::Frame frame;
    auto sample = [&](bool detailed) {
        auto result=player.readFocus(detailed,frame);
        if (result==Player::FocusResult::unavailable) throw std::runtime_error("no filter metadata");
        return result==Player::FocusResult::fresh;
    };
    auto peak = [&] { return int(std::max_element(frame.spectrum.begin(),frame.spectrum.end())-frame.spectrum.begin()); };
    wait([&] { return sample(true) && frame.levels[1]>65 && peak()>=52 && peak()<=57; });
    if (player.str("current-ao")!="null") throw std::runtime_error("not a null output");
    const auto pcm=fs::u8path(argv[2]);
    // Render another copy with the live bank still installed; Python compares
    // the emitted samples, including L/R ordering, against the original WAV.
    player.command({"stop"});
    player.command({"set","ao","pcm"});
    player.command({"set","ao-pcm-file",argv[2]});
    player.command({"set","ao-pcm-waveheader","no"});
    player.command({"set","audio-format","s16"});
    player.command({"set","volume","100"});
    player.command({"loadfile",argv[1]});
    wait([&] { return fs::exists(pcm) && player.str("idle-active")=="yes"; });
    player.command({"set","ao","null"});
    player.command({"loadfile",argv[1]});
    wait([&] { return sample(true) && frame.levels[1]>65; });
    const int loud=frame.spectrum[peak()];
    eq::Curve attenuated{}; attenuated[0]=-8; // 20 dB below nominal unity
    player.setEqualizer(&attenuated);
    wait([&] { return sample(true) && frame.spectrum[peak()]<loud-24 && frame.spectrum[peak()]>20; });
    player.setEqualizer(nullptr);
    player.command({"seek","2.5","absolute+exact"});
    wait([&] { return sample(true) && frame.levels==std::array<int,3>{} && frame.spectrum==std::array<int,128>{}; });
    player.command({"seek","0","absolute+exact"});
    player.stopFocus();
    player.command({"af","add","@fixture:lavfi=[volume=1]"});
    wait([&] { return sample(false) && frame.levels[1]>65; });
    player.stopFocus();
    auto filters=player.str("af");
    if (filters.find("nicomusic-focus")!=string::npos || filters.find("@fixture")==string::npos)
        throw std::runtime_error("incorrect filter cleanup");
    return 0;
} catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
