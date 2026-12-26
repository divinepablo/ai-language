#pragma once

// OS-specific behavior lives here and nowhere else, so frontend/MIR/backend
// code never branches on the host operating system.

#include <filesystem>
#include <string>
#include <vector>

namespace anvil::platform {

struct ProcessResult {
    bool launched = false; // false: the executable could not be started
    int exitCode = 0;
    std::string output; // merged stdout/stderr
};

/// Runs `program` with `args`, waits, and captures its output.
ProcessResult runProcess(const std::string& program, const std::vector<std::string>& args);

/// Runs `program` with `args` on the caller's own terminal: nothing is captured, so
/// interactive programs work. A program killed by a signal reports 128 + the signal.
ProcessResult runInteractive(const std::string& program, const std::vector<std::string>& args);

/// Sets an environment variable for this process and the ones it starts.
void setEnvironment(const std::string& name, const std::string& value);

/// Runs generated code that may crash. If it does, `crashed` gets the signal number, on a
/// stack of its own, and has to end in leaveGuarded(); so may the code itself. Ctrl-C
/// ends it too. Returns whether `start` returned normally.
bool runGuarded(void (*start)(), void (*crashed)(int));

/// Goes back to the innermost runGuarded, abandoning everything it called.
[[noreturn]] void leaveGuarded();

/// Whether a person is typing the input.
bool stdinIsTerminal();

/// Stops Windows from translating line endings on stdin and stdout, for protocols that
/// count bytes.
void useBinaryStdio();

/// Absolute path of the running executable (used to locate sibling tools).
std::filesystem::path executablePath();

/// The platform's conventional executable extension (".exe" on Windows, else "").
std::string executableSuffix();

/// Locates a C toolchain driver able to link objects into an executable.
/// Tries, in order: the ANVIL_CC environment variable, a clang sitting next to
/// anvilc, then clang/gcc/cc on PATH. Returns an empty string if none is found.
std::string findLinkerDriver();

/// Locates an auxiliary toolchain executable by name (e.g. "wasm-ld"): the
/// `envVar` override if set and non-empty, then a copy sitting next to anvilc,
/// then PATH. Returns an empty string if not found.
std::string findTool(const std::string& name, const char* envVar = nullptr);

/// Where the standard library can be, in order, for a program next to anvilc.
std::vector<std::filesystem::path> standardLibraryDirs();

} // namespace anvil::platform
