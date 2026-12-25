#pragma once

#include <string>
#include <vector>

namespace anvil::tool {

using Args = std::vector<std::string>;

// Exit codes: 0 success, 1 the work failed (errors, failing tests, unformatted
// files), 2 the command was used wrongly. `run` returns the program's own code.
int cmdNew(const Args& args);
int cmdBuild(const Args& args);
int cmdRun(const Args& args);
int cmdCheck(const Args& args);
int cmdTest(const Args& args);
int cmdFmt(const Args& args);
int cmdWatch(const Args& args);
int cmdRepl(const Args& args);
int cmdDoc(const Args& args);
int cmdExplain(const Args& args);
int cmdVersion();

} // namespace anvil::tool
