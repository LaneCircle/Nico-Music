#include "player.hpp"
#include <charconv>
#include <cstring>
#include <locale>
#include <sstream>

namespace {
std::string label(int group) { return "nicomusic-focus-"+std::to_string(group); }

// mpv can also report unknown or custom speaker maps. Never guess their
// routing or feed an unrecognized layout to the playback filter chain.
bool supported(const std::string& name, int channels) {
    static constexpr std::pair<const char*,int> layouts[] = {
        {"mono",1},{"stereo",2},{"2.1",3},{"3.0",3},{"3.0(back)",3},
        {"quad",4},{"quad(side)",4},{"4.0",4},{"3.1",4},{"4.1",5},{"5.0",5},{"5.0(side)",5},
        {"5.1",6},{"5.1(side)",6},{"6.0",6},{"hexagonal",6},{"6.1",7},{"7.0",7},
        {"7.1",8},{"7.1(wide)",8},{"octagonal",8}
    };
    for (const auto& item : layouts)
        if (channels==item.second && name==item.first) return true;
    return false;
}
// Keep the program channels first and unfiltered. Append pairs of analysis
// channels, measure per-channel RMS on that same frame, then discard the extra
// channels. pan's pure channel mapping copies the program and frame metadata.
// Split into banks to stay below FFmpeg's channel limit and read one metadata
// map per bank, not one synchronous mpv request per frequency.
std::string banks(int count, int rate, int channels, const std::string& layout) {
    std::ostringstream g;
    g.imbue(std::locale::classic());
    for (int first=0; first<count; first+=focus::groupSize) {
        int n=std::min(focus::groupSize,count-first);
        if (first) g << ',';
        g << '@' << label(first/focus::groupSize) << ":lavfi=[aformat=channel_layouts=" << layout
          << ":sample_fmts=dbl,asplit[program][probe];[probe]aformat=channel_layouts=stereo,asplit=" << n;
        for (int i=0;i<n;++i) g << "[p" << i << ']';
        for (int i=0;i<n;++i) {
            g << ";[p" << i << ']';
            const int band=first+i;
            if (band==0) g << "lowpass=f=180";
            else if (band==1) {
                g << "highpass=f=180";
                if (rate>6400) g << ",lowpass=f=3200";
            } else if (band==2) g << (rate>6400 ? "highpass=f=3200" : "volume=0");
            else {
                double lo=focus::edge(band-3), hi=std::min(focus::edge(band-2),rate*.5);
                if (hi<=lo) g << "volume=0";
                else g << "bandpass=f=" << std::sqrt(lo*hi) << ":t=h:w=" << hi-lo;
            }
            g << "[b" << i << ']';
        }
        g << ";[program]";
        for (int i=0;i<n;++i) g << "[b" << i << ']';
        g << "amerge=inputs=" << n+1 << ",astats=metadata=1:reset=1:measure_perchannel=RMS_level:measure_overall=none,pan=" << layout;
        for (int i=0;i<channels;++i) g << "|c" << i << "=c" << i;
        g << ']';
    }
    return g.str();
}
}

void Player::stopFocus() {
    if (!focusGroups) return;
    std::string labels;
    for (int i=0;i<focusGroups;++i) labels+=(i ? ",@" : "@")+label(i);
    const char* clear[]={"af","remove",labels.c_str(),nullptr};
    run(ctx,clear);
    focusGroups=0;
}

Player::FocusResult Player::readFocus(bool detailed, focus::Frame& frame) {
    using Clock=std::chrono::steady_clock;
    const auto rate=int(integer("audio-params/samplerate",0));
    const auto channels=int(integer("audio-params/channel-count",0));
    const auto layout=str("audio-params/channels");
    if (!rate || !channels || layout.empty()) return FocusResult::waiting;
    if (rate<=360 || !supported(layout,channels)) return FocusResult::unavailable;
    const int count=focus::broad+(detailed ? focus::bands : 0);
    if (!focusGroups || focusRate!=rate || focusLayout!=layout || focusDetailed!=detailed) {
        stopFocus();
        const auto filters=banks(count,rate,channels,layout);
        const char* add[]={"af","add",filters.c_str(),nullptr};
        focusGroups=(count+focus::groupSize-1)/focus::groupSize;
        if (run(ctx,add)<0) {
            stopFocus(); // Remove only our labels, including any partially added bank.
            return FocusResult::unavailable;
        }
        focusRate=rate; focusLayout=layout; focusDetailed=detailed;
        focusDeadline=Clock::now()+std::chrono::seconds(2);
    }
    for (int bank=0;bank<focusGroups;++bank) {
        mpv_node node{};
        auto property="af-metadata/"+label(bank);
        const int first=bank*focus::groupSize, n=std::min(focus::groupSize,count-first);
        std::array<double,focus::groupSize> power{};
        int seen=0;
        if (get(ctx,property.c_str(),MPV_FORMAT_NODE,&node)>=0) {
            if (node.format==MPV_FORMAT_NODE_MAP) {
                const auto& list=*node.u.list;
                constexpr char prefix[]="lavfi.astats.";
                for (int i=0;i<list.num;++i) {
                    const char* key=list.keys[i];
                    if (list.values[i].format!=MPV_FORMAT_STRING || std::strncmp(key,prefix,sizeof(prefix)-1)) continue;
                    int ch=0; auto parsed=std::from_chars(key+sizeof(prefix)-1,key+std::strlen(key),ch);
                    if (parsed.ec!=std::errc{} || std::strcmp(parsed.ptr,".RMS_level")) continue;
                    ch-=channels+1;
                    if (ch<0 || ch>=2*n) continue;
                    const char* value=list.values[i].u.string;
                    double db=0;
                    if (std::from_chars(value,value+std::strlen(value),db).ec!=std::errc{}) continue;
                    if (std::isfinite(db)) power[ch/2]+=.5*std::pow(10.,db/10);
                    ++seen;
                }
            }
            freeNode(&node);
        }
        if (seen!=2*n) {
            if (Clock::now()<focusDeadline) return FocusResult::waiting;
            stopFocus();
            return FocusResult::unavailable;
        }
        for (int i=0;i<n;++i) {
            int band=first+i, value=focus::level(power[i],band);
            if (band<focus::broad) frame.levels[band]=value;
            else frame.spectrum[band-focus::broad]=value;
        }
    }
    focusDeadline=Clock::now()+std::chrono::seconds(2);
    return FocusResult::fresh;
}
