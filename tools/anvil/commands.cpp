#include "commands.hpp"

#include "compiler.hpp"
#include "docs.hpp"
#include "manifest.hpp"

#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/platform/platform.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <optional>
#include <thread>

namespace anvil::tool {

namespace fs = std::filesystem;

namespace {

int usageError(const std::string& message) {
    std::fprintf(stderr, "anvil: %s\n", message.c_str());
    return 2;
}

int failure(const std::string& message) {
    std::fprintf(stderr, "anvil: %s\n", message.c_str());
    return 1;
}

/// What a command works on: a project, or one file outside of any.
struct Target {
    std::optional<Manifest> manifest;
    fs::path file; // the program's root module
    std::string name;
    fs::path buildDir;
    std::vector<fs::path> searchDirs; // for imports, beyond the file's own directory
};

/// Deletes a clone. Git marks its objects read-only, which stops Windows from deleting them.
void removeClone(const fs::path& dir) {
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code ignored;
        if (!it->is_symlink(ignored))
            fs::permissions(it->path(), fs::perms::owner_write, fs::perm_options::add, ignored);
    }
    fs::remove_all(dir, ec);
}

/// Clones a dependency at its tag or commit. Branches are refused, since what they mean
/// changes over time.
bool fetchPackage(const Dependency& dep, const fs::path& into, std::string& error) {
    const std::string &url = dep.spec.at("git"), &rev = dep.spec.at("rev");
    std::fprintf(stderr, "Fetching %s %s from %s\n", dep.name.c_str(), rev.c_str(), url.c_str());
    fs::path partial = into;
    partial += ".partial"; // renamed when complete, so an interrupted fetch is not mistaken for one
    std::error_code ec;
    removeClone(partial);
    fs::create_directories(partial.parent_path(), ec);

    auto git = [](const std::vector<std::string>& args) {
        return platform::runProcess("git", args);
    };
    auto cloned = git({"clone", "--quiet", "--no-checkout", "--", url, partial.string()});
    if (!cloned.launched) {
        error = "needs 'git', which is not on PATH";
        return false;
    }
    if (cloned.exitCode != 0) {
        error = "could not be fetched:\n" + cloned.output;
        return false;
    }
    std::vector<std::string> inside{"-C", partial.string()};
    auto resolves = [&](const std::string& name) {
        auto args = inside;
        args.insert(args.end(), {"rev-parse", "--verify", "--quiet", name + "^{commit}"});
        return git(args).exitCode == 0;
    };
    bool isHash = rev.size() >= 7 && rev.find_first_not_of("0123456789abcdef") == std::string::npos;
    std::string commit = "refs/tags/" + rev;
    if (!resolves(commit))
        commit = rev;
    if (commit == rev && !(isHash && resolves(rev))) {
        removeClone(partial);
        error = "has no tag or commit '" + rev + "' in " + url;
        return false;
    }
    auto args = inside;
    args.insert(args.end(), {"checkout", "--quiet", "--detach", commit});
    if (auto result = git(args); result.exitCode != 0) {
        error = "could not be checked out:\n" + result.output;
        return false;
    }
    fs::rename(partial, into, ec);
    if (ec)
        error = "could not be stored in " + into.string();
    return !ec;
}

/// Resolves the target from an optional file argument. Returns 0, or the exit code to
/// stop with.
int resolveTarget(const std::string& fileArg, Target& target) {
    std::error_code ec;
    if (!fileArg.empty() && !fs::is_regular_file(fileArg, ec))
        return usageError("no such file: " + fileArg);

    auto manifestPath =
        findManifest(fileArg.empty() ? fs::current_path() : fs::absolute(fileArg).parent_path());
    if (manifestPath) {
        std::string error;
        target.manifest = loadManifest(*manifestPath, error);
        if (!target.manifest)
            return failure(error);
        target.searchDirs.push_back(target.manifest->sourceDir());
        if (!dependencyDirs(*target.manifest, target.searchDirs, error, fetchPackage))
            return failure(error);
    }

    if (!fileArg.empty()) {
        target.file = fileArg;
        target.name = target.file.stem().string();
    } else if (target.manifest) {
        target.file = target.manifest->entryPath();
        target.name = target.manifest->name;
        if (!fs::exists(target.file, ec))
            return failure("the entry point " + target.file.string() +
                           " does not exist (see 'entry' in anvil.toml)");
    } else {
        return usageError("no anvil.toml here or in a parent directory; give a .anv file, or "
                          "create a project with 'anvil new <name>'");
    }
    target.buildDir = target.manifest ? target.manifest->root / "build"
                                      : fs::absolute(target.file).parent_path() / "build";
    useSearchPath(target.searchDirs);
    return 0;
}

std::string compiler() {
    std::string found = findCompiler();
    if (found.empty())
        std::fprintf(stderr, "anvil: %s\n", NoCompiler);
    return found;
}

/// What platform::runInteractive reports for a program killed by SIGSEGV.
constexpr int SegmentationFault = 128 + 11;

/// Compiles `source` to `output`, passing the compiler's own messages through.
bool compileTo(const fs::path& source, const fs::path& output, bool release,
               const Args& options = {}) {
    std::string anvilc = compiler();
    if (anvilc.empty())
        return false;
    std::error_code ec;
    fs::create_directories(output.parent_path(), ec);
    std::vector<std::string> args{source.string(), "-o", output.string()};
    if (release)
        args.push_back("-O2");
    else
        args.insert(args.end(), {"-g", "--checks"});
    args.insert(args.end(), options.begin(), options.end());
    auto result = platform::runInteractive(anvilc, args);
    return result.launched && result.exitCode == 0;
}

fs::path executableFor(const Target& target) {
    return target.buildDir / (target.name + platform::executableSuffix());
}

/// Splits off one optional file argument; anything else is an error.
bool takeFile(const Args& args, std::string& file, std::string& error) {
    for (const std::string& arg : args) {
        if (!arg.empty() && arg[0] == '-') {
            error = "unknown option '" + arg + "'";
            return false;
        }
        if (!file.empty()) {
            error = "expected one file, got '" + file + "' and '" + arg + "'";
            return false;
        }
        file = arg;
    }
    return true;
}

bool takeFlag(Args& args, const std::string& flag) {
    auto it = std::find(args.begin(), args.end(), flag);
    if (it == args.end())
        return false;
    args.erase(it);
    return true;
}

/// Every .anv file under `dir`, sorted, skipping build output and hidden directories.
std::vector<fs::path> sourcesUnder(const fs::path& dir) {
    std::vector<fs::path> files;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(
             dir, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::string name = it->path().filename().string();
        if (it->is_directory(ec) && (name == "build" || name[0] == '.')) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->path().extension() == ".anv" && it->is_regular_file(ec))
            files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    return files;
}

std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

/// Writes through a temporary file, so an interrupted write never truncates source.
bool writeFile(const fs::path& path, const std::string& text) {
    fs::path temporary = path;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary);
        out << text;
        if (!out.flush())
            return false;
    }
    std::error_code ec;
    fs::rename(temporary, path, ec);
    if (ec)
        fs::remove(temporary, ec);
    return !ec && fs::exists(path);
}

std::string displayPath(const fs::path& path) {
    std::error_code ec;
    fs::path relative = fs::relative(path, fs::current_path(), ec);
    return ec || relative.empty() ? path.string() : relative.generic_string();
}

} // namespace

// ---------------------------------------------------------------------------
// new
// ---------------------------------------------------------------------------

int cmdNew(const Args& args) {
    if (args.size() != 1 || args[0].empty() || args[0][0] == '-')
        return usageError("usage: anvil new <name>");
    fs::path root = args[0];
    std::string name = root.filename().string();
    std::string error;
    std::string manifest = "[package]\nname = \"" + name +
                           "\"\nversion = \"0.1.0\"\n"
                           "entry = \"src/main.anv\"\n\n[dependencies]\n";
    if (!parseManifest(manifest, error))
        return usageError(error.substr(error.find(' ') + 1));
    std::error_code ec;
    if (fs::exists(root, ec))
        return failure("'" + args[0] + "' already exists");

    fs::create_directories(root / "src", ec);
    fs::create_directories(root / "tests", ec);
    bool ok = writeFile(root / "anvil.toml", manifest) &&
              writeFile(root / ".gitignore", "build/\n") &&
              writeFile(root / "src" / "main.anv", "module main\n"
                                                   "\n"
                                                   "use std.io\n"
                                                   "use greeting\n"
                                                   "\n"
                                                   "main :: fn() -> i32 {\n"
                                                   "    io.println(greeting.text())\n"
                                                   "    return 0\n"
                                                   "}\n") &&
              writeFile(root / "src" / "greeting.anv", "module greeting\n"
                                                       "\n"
                                                       "# What the program says.\n"
                                                       "pub text :: fn() -> str {\n"
                                                       "    return \"Hello from Anvil!\"\n"
                                                       "}\n") &&
              writeFile(root / "tests" / "greeting_test.anv",
                        "module greeting_test\n"
                        "\n"
                        "use std.testing\n"
                        "use greeting\n"
                        "\n"
                        "# 'anvil test' runs every function whose name starts with test_.\n"
                        "test_greeting :: fn() {\n"
                        "    testing.expect_str(greeting.text(), \"Hello from Anvil!\", "
                        "\"the greeting\")\n"
                        "}\n");
    if (!ok)
        return failure("could not write the project files in '" + args[0] + "'");
    std::printf("Created %s. Next:\n\n    cd %s\n    anvil run\n    anvil test\n", name.c_str(),
                args[0].c_str());
    return 0;
}

// ---------------------------------------------------------------------------
// build, run, check
// ---------------------------------------------------------------------------

int cmdBuild(const Args& given) {
    Args args = given;
    bool release = takeFlag(args, "--release");
    std::string file, error;
    if (!takeFile(args, file, error))
        return usageError(error);
    Target target;
    if (int code = resolveTarget(file, target))
        return code;
    if (!compileTo(target.file, executableFor(target), release))
        return 1;
    std::printf("Built %s\n", displayPath(executableFor(target)).c_str());
    return 0;
}

int cmdRun(const Args& given) {
    auto separator = std::find(given.begin(), given.end(), "--");
    Args args(given.begin(), separator);
    Args programArgs(separator == given.end() ? separator : separator + 1, given.end());
    bool release = takeFlag(args, "--release");
    std::string file, error;
    if (!takeFile(args, file, error))
        return usageError(error + (file.empty() ? ""
                                                : "; the program's own arguments go after "
                                                  "'--'"));
    Target target;
    if (int code = resolveTarget(file, target))
        return code;
    if (!compileTo(target.file, executableFor(target), release))
        return 1;
    auto result = platform::runInteractive(executableFor(target).string(), programArgs);
    if (!result.launched)
        return failure("could not start " + executableFor(target).string());
    if (result.exitCode == SegmentationFault)
        std::fputs("anvil: the program crashed. If no 'panic' is shown above, it ran out of "
                   "stack, most likely by\nendless recursion.\n",
                   stderr);
    return result.exitCode;
}

int cmdRepl(const Args& args) {
    if (!args.empty())
        return usageError("'repl' takes no arguments");
    std::string repl = platform::findTool("anvil-repl", "ANVIL_REPL");
    if (repl.empty())
        return failure("cannot find 'anvil-repl'; it belongs next to 'anvil'");
    // Inside a project, its modules can be imported.
    if (findManifest(fs::current_path())) {
        Target target;
        if (int code = resolveTarget("", target))
            return code;
    }
    return platform::runInteractive(repl, {}).exitCode;
}

int cmdCheck(const Args& args) {
    std::string file, error;
    if (!takeFile(args, file, error))
        return usageError(error);
    Target target;
    if (int code = resolveTarget(file, target))
        return code;
    std::string anvilc = compiler();
    if (anvilc.empty())
        return 1;
    return platform::runInteractive(anvilc, {"--check", target.file.string()}).exitCode == 0 ? 0
                                                                                             : 1;
}

// ---------------------------------------------------------------------------
// test
// ---------------------------------------------------------------------------

namespace {

struct TestFile {
    fs::path path;
    std::string module;
    fs::path base; // where 'use <module>' finds the file
    std::vector<std::string> tests;
};

void printErrors(const Json& answer) {
    std::string text = errorText(answer) + errorTotal(answer["diagnostics"].array().size());
    std::fputs(text.c_str(), stderr);
}

uint32_t lineOf(const fs::path& path, uint32_t offset) {
    SourceManager sources;
    auto file = sources.addFileFromDisk(path.string());
    return file ? sources.lineCol(*file, offset).line : 0;
}

/// Finds the tests in one file. Returns false on a problem worth stopping for.
bool discover(const fs::path& path, const std::string& filter, TestFile& out) {
    std::string error;
    auto outline = ask("outline", path, error);
    if (!outline) {
        failure(error);
        return false;
    }
    if (hasErrors(*outline)) {
        printErrors(*outline);
        return false;
    }

    out.path = path;
    for (const Json& declaration : (*outline)["declarations"].array()) {
        const std::string& name = declaration["name"].str();
        if (declaration["kind"].str() != "function" || declaration["body"].isNull() ||
            name.rfind("test_", 0) != 0)
            continue;
        if (declaration["parameters"].number() != 0 || !declaration["returns"].isNull()) {
            std::fprintf(stderr,
                         "anvil: %s:%u: '%s' is not run: a test takes no parameters and "
                         "returns nothing\n",
                         displayPath(path).c_str(),
                         lineOf(path, Range(declaration["nameSpan"]).begin), name.c_str());
            return false;
        }
        std::string full = path.stem().string() + "." + name;
        if (full.find(filter) != std::string::npos)
            out.tests.push_back(name);
    }
    if (out.tests.empty())
        return true;

    // The runner imports the file by module name, so the two have to agree.
    out.module = (*outline)["files"].at(0)["module"].str();
    fs::path expected, base = fs::absolute(path);
    for (size_t begin = 0, end = 0; end != std::string::npos; begin = end + 1) {
        end = out.module.find('.', begin);
        expected /= out.module.substr(begin, end - begin);
        base = base.parent_path();
    }
    expected += ".anv";
    std::error_code ec;
    if (!fs::equivalent(base / expected, path, ec)) {
        std::fprintf(stderr,
                     "anvil: %s declares 'module %s'; to be tested, a file must be named after "
                     "its module (%s)\n",
                     displayPath(path).c_str(), out.module.c_str(),
                     expected.generic_string().c_str());
        return false;
    }
    out.base = base;
    return true;
}

/// Two generated modules drive a test file. The calls sit in their own module because
/// the tested one may be called 'main', which the program's root cannot import. The
/// compiler lets that module call private functions, so tests need no 'pub'.
bool writeRunner(const TestFile& file, const fs::path& dir) {
    std::string alias = file.module.substr(file.module.rfind('.') + 1);
    std::string calls = "module anvil_test_calls\n\nuse " + file.module +
                        "\n\npub anvil_call :: fn(index: i32) {\n    match index {\n";
    for (size_t i = 0; i < file.tests.size(); ++i)
        calls += "        " + std::to_string(i) + " -> { " + alias + "." + file.tests[i] + "() }\n";
    calls += "        _ -> { }\n    }\n}\n";
    std::string root = "module anvil_test_main\n\nuse std.testing\nuse anvil_test_calls\n\n"
                       "main :: fn(argc: i32, argv: ^^u8) -> i32 {\n"
                       "    index := 0\n"
                       "    text := argv[1]\n"
                       "    i := 0\n"
                       "    while text[i] != 0 {\n"
                       "        index = index * 10 + cast(i32, text[i]) - 48\n"
                       "        i += 1\n"
                       "    }\n"
                       "    anvil_test_calls.anvil_call(index)\n"
                       "    if testing.failed() != 0 {\n"
                       "        return 1\n"
                       "    }\n"
                       "    return 0\n"
                       "}\n";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return writeFile(dir / "anvil_test_calls.anv", calls) &&
           writeFile(dir / "anvil_test_main.anv", root);
}

} // namespace

int cmdTest(const Args& given) {
    Args args = given;
    std::string filter;
    auto option = std::find(args.begin(), args.end(), "--filter");
    if (option != args.end()) {
        if (option + 1 == args.end())
            return usageError("--filter needs a piece of a test's name");
        filter = *(option + 1);
        args.erase(option, option + 2);
    }
    std::string file, error;
    if (!takeFile(args, file, error))
        return usageError(error);
    Target target;
    if (int code = resolveTarget(file, target))
        return code;

    std::vector<fs::path> files =
        file.empty() ? sourcesUnder(target.manifest->root) : std::vector<fs::path>{file};
    int passed = 0, failed = 0;
    bool broken = false;
    auto started = std::chrono::steady_clock::now();
    int number = 0;
    for (const fs::path& path : files) {
        TestFile tests;
        if (!discover(path, filter, tests)) {
            broken = true;
            continue;
        }
        if (tests.tests.empty())
            continue;

        fs::path dir = target.buildDir / "tests" / std::to_string(number++);
        fs::path exe = dir / ("runner" + platform::executableSuffix());
        std::vector<fs::path> dirs{tests.base};
        dirs.insert(dirs.end(), target.searchDirs.begin(), target.searchDirs.end());
        useSearchPath(dirs);
        if (!writeRunner(tests, dir))
            return failure("cannot write to " + dir.string());
        if (!compileTo(dir / "anvil_test_main.anv", exe, /*release=*/false,
                       {"--insider=anvil_test_calls"})) {
            std::printf("FAIL  %s does not compile\n", displayPath(path).c_str());
            broken = true;
            continue;
        }

        // One process per test: a crash fails that test and no other.
        for (size_t i = 0; i < tests.tests.size(); ++i) {
            auto result = platform::runProcess(exe.string(), {std::to_string(i)});
            std::string name = path.stem().string() + "." + tests.tests[i];
            if (result.launched && result.exitCode == 0) {
                ++passed;
                std::printf("ok    %s\n", name.c_str());
                continue;
            }
            ++failed;
            std::printf("FAIL  %s\n", name.c_str());
            size_t begin = 0;
            while (begin < result.output.size()) {
                size_t end = std::min(result.output.find('\n', begin), result.output.size());
                std::printf("      %s\n", result.output.substr(begin, end - begin).c_str());
                begin = end + 1;
            }
            if (result.exitCode == SegmentationFault &&
                result.output.find("panic: ") == std::string::npos)
                std::printf("      the test ran out of stack; is there endless recursion?\n");
            else if (result.exitCode != 1)
                std::printf("      the test crashed (exit code %d)\n", result.exitCode);
        }
    }

    double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    if (passed + failed == 0 && !broken) {
        std::printf("No tests found%s. A test is a function named test_..., taking no "
                    "parameters.\n",
                    filter.empty() ? "" : (" matching '" + filter + "'").c_str());
        return filter.empty() ? 0 : 1;
    }
    std::printf("\n%d passed, %d failed in %.1f s\n", passed, failed, seconds);
    return failed > 0 || broken ? 1 : 0;
}

// ---------------------------------------------------------------------------
// fmt
// ---------------------------------------------------------------------------

int cmdFmt(const Args& given) {
    Args args = given;
    bool checkOnly = takeFlag(args, "--check");
    std::vector<fs::path> files;
    std::error_code ec;
    if (args.empty()) {
        auto manifest = findManifest(fs::current_path());
        files = sourcesUnder(manifest ? manifest->parent_path() : fs::current_path());
    }
    for (const std::string& arg : args) {
        if (!arg.empty() && arg[0] == '-')
            return usageError("unknown option '" + arg + "'; the layout has no settings");
        if (fs::is_directory(arg, ec)) {
            std::vector<fs::path> found = sourcesUnder(arg);
            files.insert(files.end(), found.begin(), found.end());
        } else if (fs::exists(arg, ec)) {
            files.push_back(arg);
        } else {
            return usageError("no such file or directory: " + arg);
        }
    }

    int changed = 0;
    bool broken = false;
    for (const fs::path& path : files) {
        std::string error;
        auto answer = ask("format", path, error);
        if (!answer || hasErrors(*answer)) {
            if (answer)
                printErrors(*answer);
            else
                failure(error);
            broken = true;
            continue;
        }
        const std::string& formatted = (*answer)["formatted"].str();
        if (formatted == readFile(path))
            continue;
        ++changed;
        std::printf("%s%s\n", checkOnly ? "needs formatting: " : "formatted ",
                    displayPath(path).c_str());
        if (!checkOnly && !writeFile(path, formatted)) {
            std::fprintf(stderr, "anvil: cannot write %s\n", path.string().c_str());
            broken = true;
        }
    }
    return broken || (checkOnly && changed > 0) ? 1 : 0;
}

// ---------------------------------------------------------------------------
// watch
// ---------------------------------------------------------------------------

int cmdWatch(const Args& args) {
    std::string command = args.empty() ? "check" : args[0];
    if (command != "check" && command != "run" && command != "test")
        return usageError("'watch' repeats check, run or test, not '" + command + "'");
    Args rest(args.empty() ? args.begin() : args.begin() + 1, args.end());

    std::string file;
    for (const std::string& arg : rest) {
        if (arg == "--")
            break;
        if (arg.size() > 4 && arg.substr(arg.size() - 4) == ".anv")
            file = arg;
    }
    auto snapshot = [&] {
        // Recomputed every time: files come and go, and so do dependencies.
        std::map<fs::path, fs::file_time_type> times;
        std::error_code ec;
        std::vector<fs::path> dirs;
        auto manifestPath =
            findManifest(file.empty() ? fs::current_path() : fs::absolute(file).parent_path());
        if (manifestPath) {
            times[*manifestPath] = fs::last_write_time(*manifestPath, ec);
            dirs.push_back(manifestPath->parent_path());
            std::string error;
            if (auto manifest = loadManifest(*manifestPath, error))
                dependencyDirs(*manifest, dirs, error);
        } else {
            dirs.push_back(file.empty() ? fs::current_path() : fs::absolute(file).parent_path());
        }
        for (const fs::path& dir : dirs)
            for (const fs::path& path : sourcesUnder(dir))
                times[path] = fs::last_write_time(path, ec);
        return times;
    };

    while (true) {
        auto before = snapshot(); // taken first, so a save during the run is not missed
        int code = command == "run"    ? cmdRun(rest)
                   : command == "test" ? cmdTest(rest)
                                       : cmdCheck(rest);
        if (code == 2)
            return code;
        if (command == "check" && code == 0)
            std::puts("no errors");
        std::puts("[watching for changes, Ctrl+C to stop]");
        std::fflush(stdout);
        while (snapshot() == before)
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        std::puts("");
    }
}

// ---------------------------------------------------------------------------
// doc
// ---------------------------------------------------------------------------

int cmdDoc(const Args& given) {
    Args args = given;
    bool onlyStd = takeFlag(args, "--std");
    fs::path out;
    if (!args.empty() && args[0] == "-o") {
        if (args.size() < 2)
            return usageError("'-o' needs a directory");
        out = args[1];
        args.erase(args.begin(), args.begin() + 2);
    }
    if (!args.empty())
        return usageError("'doc' takes only --std and -o <dir>, not '" + args[0] + "'");

    std::string title = "Anvil standard library";
    std::vector<DocGroup> groups;
    fs::path base = fs::current_path();
    auto manifestPath = findManifest(base);
    if (!onlyStd && manifestPath) {
        std::string error;
        auto manifest = loadManifest(*manifestPath, error);
        std::vector<fs::path> dirs;
        if (!manifest || !dependencyDirs(*manifest, dirs, error, fetchPackage))
            return failure(error);
        title = manifest->name;
        base = manifest->root;
        groups.push_back({"Modules", sourcesUnder(manifest->sourceDir())});
        DocGroup dependencies{"Dependencies", {}};
        for (const fs::path& dir : dirs)
            for (const fs::path& file : sourcesUnder(dir))
                dependencies.files.push_back(file);
        groups.push_back(std::move(dependencies));
    }
    fs::path stdlib;
    std::error_code ec;
    for (const fs::path& dir : platform::standardLibraryDirs())
        if (stdlib.empty() && fs::is_directory(dir / "std", ec))
            stdlib = dir.lexically_normal();
    if (stdlib.empty())
        return failure("cannot find the standard library; it belongs next to 'anvil'");
    groups.push_back({"Standard library", sourcesUnder(stdlib)});

    std::string errors;
    auto page = renderDocs(title, groups, errors);
    if (!page) {
        std::fputs(errors.c_str(), stderr);
        return 1;
    }
    fs::path file = (out.empty() ? base / "build" / "doc" : out) / "index.html";
    fs::create_directories(file.parent_path(), ec);
    if (!writeFile(file, *page))
        return failure("cannot write " + file.string());
    std::printf("wrote %s\n", displayPath(file).c_str());
    return 0;
}

// ---------------------------------------------------------------------------
// explain, version
// ---------------------------------------------------------------------------

int cmdExplain(const Args& args) {
    std::string anvilc = compiler();
    if (anvilc.empty())
        return 1;
    Args full{"explain"};
    full.insert(full.end(), args.begin(), args.end());
    return platform::runInteractive(anvilc, full).exitCode;
}

int cmdVersion() {
    std::string anvilc = compiler();
    if (anvilc.empty())
        return 1;
    return platform::runInteractive(anvilc, {"--version"}).exitCode;
}

} // namespace anvil::tool
