#pragma once

#include "Command.h"
#include <string>
#include <vector>

using std::string;
using std::vector;

class History {
  public:
    static int run(const Command& cmd, const vector<string>& history);
};
