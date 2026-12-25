// anvil-repl: try Anvil a line at a time. Started by `anvil repl`.

#include "session.hpp"

#include "anvil/platform/platform.hpp"

#include <cstdio>
#include <iostream>
#include <memory>
#include <string>

namespace {

const char* const Help = "Enter an expression to see its value, or any statement, declaration or\n"
                         "import. Entering a name again replaces what it meant.\n"
                         "\n"
                         "  :type <expression>   show a type without running anything\n"
                         "  :list                show what has been defined\n"
                         "  :reset               forget everything\n"
                         "  :quit                leave (so does Ctrl-D)\n"
                         "\n"
                         "An empty line gives up on an unfinished entry.\n";

} // namespace

int main() {
    using namespace anvil::repl;
    bool interactive = anvil::platform::stdinIsTerminal();
    std::string error;
    auto session = std::make_unique<Session>(error);
    if (!error.empty()) {
        std::fprintf(stderr, "anvil: cannot run code on this machine: %s\n", error.c_str());
        return 1;
    }
    if (interactive)
        std::puts("Anvil. ':help' explains, ':quit' leaves.");

    bool failed = false;
    std::string entry, line;
    for (;;) {
        if (interactive) {
            std::fputs(entry.empty() ? "> " : ". ", stdout);
            std::fflush(stdout);
        }
        if (!std::getline(std::cin, line)) {
            if (interactive)
                std::puts("");
            break;
        }
        if (!line.empty() && line.back() == '\r')
            line.pop_back();

        if (entry.empty() && !line.empty() && line[0] == ':') {
            std::string command = line.substr(0, line.find(' '));
            if (command == ":quit" || command == ":q")
                break;
            Session::Result result;
            if (command == ":help") {
                result.output = Help;
            } else if (command == ":list") {
                result.output = session->listing();
            } else if (command == ":reset") {
                session = std::make_unique<Session>(error);
            } else if (command == ":type" && line.size() > command.size()) {
                result = session->typeOf(line.substr(command.size() + 1));
            } else {
                result = {false, "error: unknown command; ':help' lists them\n"};
            }
            std::fputs(result.output.c_str(), stdout);
            failed |= !result.ok;
            continue;
        }

        bool abandoned = !entry.empty() && line.empty() && interactive;
        entry += line + "\n";
        if (!abandoned && isIncomplete(entry))
            continue;
        if (!abandoned) {
            Session::Result result = session->eval(entry);
            std::fputs(result.output.c_str(), stdout);
            std::fflush(stdout);
            failed |= !result.ok;
        }
        entry.clear();
    }
    if (!entry.empty()) {
        std::fputs("error: the input ends inside an unfinished entry\n", stdout);
        failed = true;
    }
    // For scripts: did everything in the input work?
    return failed && !interactive ? 1 : 0;
}
