#include "anvil/platform/platform.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <limits.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace anvil::platform {

namespace {

/// Quotes one argument for the shell used by popen().
std::string quoteArg(const std::string& arg) {
#ifdef _WIN32
    // cmd.exe: wrap in double quotes and escape embedded ones.
    std::string out = "\"";
    for (char c : arg) {
        if (c == '"')
            out += "\\\"";
        else
            out += c;
    }
    out += "\"";
    return out;
#else
    std::string out = "'";
    for (char c : arg) {
        if (c == '\'')
            out += "'\\''";
        else
            out += c;
    }
    out += "'";
    return out;
#endif
}

std::string buildCommand(const std::string& program, const std::vector<std::string>& args,
                         bool mergeStderr) {
    std::string command = quoteArg(program);
    for (const std::string& arg : args)
        command += " " + quoteArg(arg);
    if (mergeStderr)
        command += " 2>&1";
#ifdef _WIN32
    // cmd.exe strips the outer quotes of a command that starts with one unless
    // the whole thing is wrapped again.
    command = "\"" + command + "\"";
#endif
    return command;
}

bool commandExists(const std::string& program) {
#ifdef _WIN32
    std::string probe = "where " + quoteArg(program) + " >nul 2>&1";
#else
    std::string probe = "command -v " + quoteArg(program) + " >/dev/null 2>&1";
#endif
    return std::system(probe.c_str()) == 0;
}

#ifndef _WIN32
/// The shell's convention: 128 + N for a program killed by signal N.
int exitCodeOf(int status) {
    if (status == -1)
        return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
#endif

} // namespace

ProcessResult runInteractive(const std::string& program, const std::vector<std::string>& args) {
    ProcessResult result;
    std::fflush(nullptr); // our own output comes first
    int status = std::system(buildCommand(program, args, /*mergeStderr=*/false).c_str());
    result.launched = status != -1;
#ifdef _WIN32
    result.exitCode = status;
#else
    result.exitCode = exitCodeOf(status);
#endif
    return result;
}

void setEnvironment(const std::string& name, const std::string& value) {
#ifdef _WIN32
    _putenv_s(name.c_str(), value.c_str());
#else
    setenv(name.c_str(), value.c_str(), /*overwrite=*/1);
#endif
}

void useBinaryStdio() {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
}

ProcessResult runProcess(const std::string& program, const std::vector<std::string>& args) {
    ProcessResult result;
    std::string command = buildCommand(program, args, /*mergeStderr=*/true);

#ifdef _WIN32
    FILE* pipe = _popen(command.c_str(), "r");
#else
    FILE* pipe = popen(command.c_str(), "r");
#endif
    if (!pipe)
        return result;

    result.launched = true;
    std::array<char, 4096> buffer{};
    while (std::fgets(buffer.data(), static_cast<int>(buffer.size()), pipe))
        result.output += buffer.data();

#ifdef _WIN32
    result.exitCode = _pclose(pipe);
#else
    int status = pclose(pipe);
    result.exitCode = exitCodeOf(status);
#endif
    return result;
}

std::filesystem::path executablePath() {
#ifdef _WIN32
    std::wstring buffer(MAX_PATH, L'\0');
    DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0)
        return {};
    buffer.resize(length);
    return std::filesystem::path(buffer);
#elif defined(__APPLE__)
    std::error_code ec;
    return std::filesystem::canonical("/proc/self/exe", ec); // best effort
#else
    std::error_code ec;
    auto path = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path{} : path;
#endif
}

std::string executableSuffix() {
#ifdef _WIN32
    return ".exe";
#else
    return {};
#endif
}

std::string findTool(const std::string& name, const char* envVar) {
    if (envVar) {
        if (const char* fromEnv = std::getenv(envVar)) {
            if (*fromEnv)
                return fromEnv;
        }
    }

    // A copy shipped next to anvilc wins: it is guaranteed compatible.
    std::filesystem::path exe = executablePath();
    if (!exe.empty()) {
        std::filesystem::path sibling = exe.parent_path() / (name + executableSuffix());
        std::error_code ec;
        if (std::filesystem::exists(sibling, ec))
            return sibling.string();
    }

    return commandExists(name) ? name : std::string{};
}

std::string findLinkerDriver() {
    if (const char* fromEnv = std::getenv("ANVIL_CC")) {
        if (*fromEnv)
            return fromEnv;
    }
    for (const char* candidate : {"clang", "gcc", "cc"}) {
        std::string found = findTool(candidate);
        if (!found.empty())
            return found;
    }
    return {};
}

} // namespace anvil::platform
