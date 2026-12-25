// anvil — the everyday command around the compiler: projects, tests, formatting.

#include "commands.hpp"

#include <cstdio>

namespace {

void printHelp() {
    std::fputs("Anvil: build, run, test and format Anvil code.\n"
               "\n"
               "usage: anvil <command> [arguments]\n"
               "\n"
               "Start a project:\n"
               "  new <name>             create a project in a new directory\n"
               "\n"
               "Work on it (inside the project, or give a .anv file):\n"
               "  run [file] [-- args]   compile and run\n"
               "  test [file] [--filter <text>]\n"
               "                         run every function named test_...\n"
               "  check [file]           report errors without building\n"
               "  build [file] [--release]\n"
               "                         compile to an executable in build/\n"
               "  fmt [paths] [--check]  rewrite files in the standard layout\n"
               "  watch [check|run|test] repeat a command whenever a file is saved\n"
               "  repl                   try code a line at a time\n"
               "\n"
               "Get help:\n"
               "  doc [--std] [-o dir]   write a reference page for the project and the\n"
               "                         standard library to build/doc/index.html\n"
               "  explain [code]         explain an error code such as E0300\n"
               "  version                print version information\n"
               "\n"
               "Exit codes: 0 success, 1 failure, 2 wrong usage. 'run' returns the\n"
               "program's own exit code.\n",
               stdout);
}

} // namespace

int main(int argc, char** argv) {
    using namespace anvil::tool;
    if (argc < 2) {
        printHelp();
        return 2;
    }
    std::string command = argv[1];
    Args args(argv + 2, argv + argc);

    if (command == "help" || command == "--help" || command == "-h") {
        printHelp();
        return 0;
    }
    if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
        printHelp();
        return 0;
    }
    if (command == "new")
        return cmdNew(args);
    if (command == "build")
        return cmdBuild(args);
    if (command == "run")
        return cmdRun(args);
    if (command == "check")
        return cmdCheck(args);
    if (command == "test")
        return cmdTest(args);
    if (command == "fmt")
        return cmdFmt(args);
    if (command == "watch")
        return cmdWatch(args);
    if (command == "repl")
        return cmdRepl(args);
    if (command == "doc")
        return cmdDoc(args);
    if (command == "explain")
        return cmdExplain(args);
    if (command == "version" || command == "--version")
        return cmdVersion();

    std::fprintf(stderr, "anvil: unknown command '%s'; run 'anvil help' for the list\n",
                 command.c_str());
    return 2;
}
