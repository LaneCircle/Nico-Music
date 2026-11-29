#pragma once
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct SourceCredentialSettings {
    std::string helper, title, help, label, placeholder;
};

struct MusicSource {
    std::string id, name, home, search, icon, version;
    // Target tag shared by every message to this package: "nm" (NicoMusic) or
    // "bm" (packages published before the rename). Missing manifest field = "bm".
    std::string protocol = "bm";
    bool sidebarPage = false;
    std::vector<std::string> hosts, fileExtensions, collectionPaths;
    std::filesystem::path folder;
    std::optional<SourceCredentialSettings> credentials;
};

// Source targets and mpv messages carry the package tag: "nm-<id>://name" for
// NicoMusic packages, "bm-<id>://name" for legacy BiliMusic packages. Both are
// accepted everywhere so old host/plugin pairs keep working after the rename.
inline std::string_view protocolTag(const std::string &protocol) {
    return protocol == "nm" ? "nm-" : "bm-";
}
inline bool isTaggedMessage(const char *name, const char *kind) {
    const std::string legacy = std::string("bm-") + kind, current = std::string("nm-") + kind;
    return !std::strcmp(name, legacy.c_str()) || !std::strcmp(name, current.c_str());
}

// Immutable snapshot of local manifests, shared by navigation, metadata and playback.
class SourceRegistry {
    std::vector<MusicSource> items;
    const MusicSource *matchFile(const std::filesystem::path &path) const;

  public:
    explicit SourceRegistry(const std::filesystem::path &root);
    const auto &all() const { return items; }
    const MusicSource *find(const std::string &id) const;
    const MusicSource *match(const std::string &url) const;
    // Keep missing provider webpages in storage, but not in library views.
    bool listed(const std::string &url) const;
    bool isCollection(const std::string &url) const;
    // Plugin target, unchanged direct media URL, or empty if unsupported.
    std::string route(const std::string &url) const;
    // Validate/decode a drive-local file URI independently of installed plugins.
    static std::filesystem::path localFile(const std::string &url);
    static std::string original(std::string mpvPath);
};
