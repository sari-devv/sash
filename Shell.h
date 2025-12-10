#pragma once

#include "Command.h"
#include "cd.h"
#include "pwd.h"
#include <functional>
#include <string>
#include <termios.h>
#include <unordered_map>
#include <vector>

using std::string;
using std::unordered_map;
using std::vector;

class Shell;

using Builtin = std::function<int(Shell&, const Command&)>;

class Shell {
  public:
    Shell();
    int init();
    int run();

    const vector<string>& getHistory() const { return m_history; }

  private:
    class RawModeTerminal;
    const char* getHomeDir();
    int execute(const Command& cmd);
    int executeExternalCmd(const Command& cmd);
    string findExecutableInPath(string executable);
    string getLineRaw(const string& prompt);

    string m_prompt{"$ "};

    vector<string> m_path;
    vector<string> m_history;
    size_t m_history_idx{0};

    /* Builtins. */

    unordered_map<string, Builtin> m_builtinMap;
};
