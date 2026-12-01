// Android implementation of the platform-specific resolver helpers.
//
// Not built on Windows. The session file lives in app-private storage; unlike
// Windows there is no DPAPI here, so the file relies on the app sandbox plus
// 0600 permissions. Wrapping it with the Android Keystore is a follow-up.
#include "common.hpp"

#include <cerrno>
#include <ctime>
#include <sys/stat.h>
#include <unistd.h>

namespace res {

std::string environment(const char* name) {
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string();
}

std::string ticks() {
    struct timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    // 100-ns ticks since 0001-01-01, matching DateTime.Ticks.
    unsigned long long unixTicks = static_cast<unsigned long long>(now.tv_sec) * 10000000ULL +
                                   static_cast<unsigned long long>(now.tv_nsec) / 100ULL;
    return std::to_string(unixTicks + 621355968000000000ULL);
}

bool fileExists(const std::string& path) { return ::access(path.c_str(), F_OK) == 0; }

void removeFile(const std::string& path) { ::unlink(path.c_str()); }

namespace {

void ensureParent(const std::string& path) {
    auto slash = path.find_last_of('/');
    if (slash == std::string::npos) return;
    std::string directory = path.substr(0, slash);
    for (std::size_t i = 1; i <= directory.size(); ++i) {
        if (i == directory.size() || directory[i] == '/') {
            std::string piece = directory.substr(0, i);
            if (!piece.empty()) ::mkdir(piece.c_str(), 0700);
        }
    }
}

} // namespace

bool readSecret(const std::string& path, const std::string&, std::string& out) {
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    char buffer[4096];
    std::size_t read = std::fread(buffer, 1, sizeof buffer, file);
    std::fclose(file);
    if (read == 0) return false;
    out.assign(buffer, read);
    return true;
}

void writeSecret(const std::string& path, const std::string&, const std::string& data) {
    ensureParent(path);
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) fail("resolve_failed", "无法保存当前用户的登录状态");
    std::size_t written = std::fwrite(data.data(), 1, data.size(), file);
    std::fflush(file);
    std::fclose(file);
    ::chmod(path.c_str(), 0600);
    if (written != data.size()) fail("resolve_failed", "无法保存当前用户的登录状态");
}

} // namespace res
