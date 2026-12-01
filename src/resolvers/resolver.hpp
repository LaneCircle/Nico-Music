// Entry points for the source resolvers.
//
// On Windows each resolver also ships as a small executable whose argv matches
// the .NET helper it replaced. On Android the same functions are called
// in-process through JNI, because spawning helpers from app storage is blocked.
#pragma once

#include <string>
#include <vector>

namespace res {

// Runs one resolver. `args` holds the command line after the program name.
// Returns the process exit code; `reply` receives the single-line JSON answer
// (empty when the resolver treats the arguments as a usage error).
int neteaseRun(const std::vector<std::string>& args, std::string& reply);
int qqmusicRun(const std::vector<std::string>& args, std::string& reply);
int fivesingRun(const std::vector<std::string>& args, std::string& reply);
int bilibiliRun(const std::vector<std::string>& args, std::string& reply);

// Credential commands for in-process callers (the Android client). The desktop
// helpers read the secret from stdin; here it is passed directly because a
// library has no stdin of its own.
enum class CredentialResult { Saved, Empty, Invalid, Failed };
CredentialResult neteaseCredential(const std::string& action, const std::string& value);
CredentialResult qqmusicCredential(const std::string& action, const std::string& value);

} // namespace res
