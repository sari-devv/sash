#include "History.h"
#include <iostream>

using std::cout;
using std::endl;

int History::run(const Command& cmd, const vector<string>& history) {
    for (size_t i = 0; i < history.size(); ++i) {
        cout << i + 1 << "  " << history[i] << endl;
    }
    return 0;
}
