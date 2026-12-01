// Windows implementation of the platform-specific resolver helpers.
#include "common.hpp"

#include <windows.h>
#include <dpapi.h>

#include <cstdio>
#include <vector>

namespace res {

std::string environment(const char* name) {
    DWORD size = GetEnvironmentVariableA(name, nullptr, 0);
    if (size == 0) return std::string();
    std::string value(size, '\0');
    DWORD written = GetEnvironmentVariableA(name, value.data(), size);
    value.resize(written);
    return value;
}

std::string ticks() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER value{};
    value.LowPart = ft.dwLowDateTime;
    value.HighPart = ft.dwHighDateTime;
    unsigned long long result = value.QuadPart + 504911232000000000ULL;
    return std::to_string(result);
}

bool fileExists(const std::string& path) {
    return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

void removeFile(const std::string& path) { DeleteFileA(path.c_str()); }

namespace {

void ensureParent(const std::string& path) {
    std::size_t slash = path.find_last_of('\\');
    if (slash == std::string::npos) return;
    std::string directory = path.substr(0, slash);
    for (std::size_t i = 1; i <= directory.size(); ++i) {
        if (i == directory.size() || directory[i] == '\\') {
            std::string piece = directory.substr(0, i);
            if (!piece.empty()) CreateDirectoryA(piece.c_str(), nullptr);
        }
    }
}

DATA_BLOB entropyBlob(const std::string& entropy) {
    return DATA_BLOB{DWORD(entropy.size()),
                     reinterpret_cast<BYTE*>(const_cast<char*>(entropy.data()))};
}

} // namespace

bool readSecret(const std::string& path, const std::string& entropy, std::string& out) {
    HANDLE file = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(file, &size);
    if (size.QuadPart <= 0 || size.QuadPart > 65536) {
        CloseHandle(file);
        return false;
    }
    std::vector<unsigned char> blob(static_cast<std::size_t>(size.QuadPart));
    DWORD read = 0;
    bool ok = ReadFile(file, blob.data(), DWORD(blob.size()), &read, nullptr) != FALSE;
    CloseHandle(file);
    if (!ok || read != blob.size()) return false;

    DATA_BLOB input{read, blob.data()};
    DATA_BLOB entropyValue = entropyBlob(entropy);
    DATA_BLOB plain{};
    if (!CryptUnprotectData(&input, nullptr, &entropyValue, nullptr, nullptr, 0, &plain)) return false;
    out.assign(reinterpret_cast<char*>(plain.pbData), plain.cbData);
    LocalFree(plain.pbData);
    return true;
}

void writeSecret(const std::string& path, const std::string& entropy, const std::string& data) {
    DATA_BLOB input{DWORD(data.size()), reinterpret_cast<BYTE*>(const_cast<char*>(data.data()))};
    DATA_BLOB entropyValue = entropyBlob(entropy);
    DATA_BLOB sealed{};
    if (!CryptProtectData(&input, nullptr, &entropyValue, nullptr, nullptr, 0, &sealed))
        fail("resolve_failed", "无法保存当前用户的登录状态");
    ensureParent(path);
    HANDLE file = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    bool ok = file != INVALID_HANDLE_VALUE &&
              WriteFile(file, sealed.pbData, sealed.cbData, &written, nullptr) != FALSE &&
              written == sealed.cbData;
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    LocalFree(sealed.pbData);
    if (!ok) fail("resolve_failed", "无法保存当前用户的登录状态");
}

} // namespace res
