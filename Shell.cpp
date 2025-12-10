#include "Shell.h"
#include "Command.h"
#include "History.h"
#include "Parser.h"

#include <cassert>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

using std::cerr;
using std::cout;
using std::endl;
using std::string;

/**
 * An RAII wrapper for managing the terminal in raw mode.
 * The constructor enables raw mode, and the destructor restores the original
 * mode.
 */
class Shell::RawModeTerminal {
  public:
    RawModeTerminal() {
        // Get the original terminal attributes
        tcgetattr(STDIN_FILENO, &m_orig_termios);

        // Create a raw copy and disable canonical mode and echo
        termios raw = m_orig_termios;
        raw.c_lflag &= ~(ECHO | ICANON);

        // Apply the raw attributes
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    }

    ~RawModeTerminal() {
        // Restore the original terminal attributes
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &m_orig_termios);
    }

    // Disable copy and assignment
    RawModeTerminal(const RawModeTerminal&) = delete;
    RawModeTerminal& operator=(const RawModeTerminal&) = delete;

  private:
    termios m_orig_termios;
};

string Shell::getLineRaw(const string& prompt) {
    // The RawModeTerminal object handles setup and teardown automatically.
    RawModeTerminal raw_mode;

    string line;
    char c;
    while (read(STDIN_FILENO, &c, 1) == 1) {
        if (iscntrl(c)) {
            if (c == 12) { // CTRL-L
                // Clear screen, then redraw prompt and current line
                write(STDOUT_FILENO, "\033[H\033[2J", 7);
                write(STDOUT_FILENO, prompt.c_str(), prompt.length());
                write(STDOUT_FILENO, line.c_str(), line.length());
            } else if (c == '\n' || c == '\r') {
                write(STDOUT_FILENO, "\n", 1);
                break;
            } else if (c == 127) { // Backspace
                if (!line.empty()) {
                    line.pop_back();
                    // Move cursor back, write space, move back again
                    write(STDOUT_FILENO, "\b \b", 3);
                }
            } else if (c == '\033') {
                // We got an escape sequence, so we need to read the next two
                // chars.
                char seq[2];
                if (read(STDIN_FILENO, &seq[0], 1) != 1) {
                    continue;
                }
                if (read(STDIN_FILENO, &seq[1], 1) != 1) {
                    continue;
                }

                if (seq[0] == '[') {
                    if (seq[1] == 'A') { // Up arrow
                        if (m_history_idx > 0) {
                            m_history_idx--;
                            // Clear the current line
                            for (size_t i = 0; i < line.length(); ++i) {
                                write(STDOUT_FILENO, "\b \b", 3);
                            }
                            line = m_history[m_history_idx];
                            write(STDOUT_FILENO, line.c_str(), line.length());
                        }
                    } else if (seq[1] == 'B') { // Down arrow
                        if (m_history_idx < m_history.size()) {
                            m_history_idx++;
                            // Clear the current line
                            for (size_t i = 0; i < line.length(); ++i) {
                                write(STDOUT_FILENO, "\b \b", 3);
                            }
                            if (m_history_idx == m_history.size()) {
                                line.clear();
                            } else {
                                line = m_history[m_history_idx];
                            }
                            write(STDOUT_FILENO, line.c_str(), line.length());
                        }
                    }
                }
            }
        } else {
            line += c;
            write(STDOUT_FILENO, &c, 1);
        }
    }
    return line;
}

/**
 * A default constructor. It initializes the home directory.
 */
Shell::Shell() {
    m_prompt = "[sash " + std::to_string(getpid()) + "]$ ";
    m_builtinMap = {{"cd", [](Shell&, const Command& cmd) { return Cd::run(cmd); }},
                    {"pwd", [](Shell&, const Command& cmd) { return Pwd::run(cmd); }},
                    {"history", [](Shell& shell, const Command& cmd) { return History::run(cmd, shell.getHistory()); }}};
}


/**
 * Initialize the shell.
 *
 * @return 0 on success, -1 on failure.
 */
int Shell::init() {
    const char* pHomeDir = getHomeDir();

    int res = chdir(pHomeDir);
    if (res < 0) {
        perror("Can't set directory to HOME");
        return -1;
    }

    const char* pPath = std::getenv("PATH");
    if (pPath != nullptr) {
        m_path = Parser::tokenize(pPath, ':');
    }

    return res;
}

/**
 * @return A string containing the path of the home directory.
 */
const char* Shell::getHomeDir() {
    const char* pHomeDirStr = std::getenv("HOME");
    assert(pHomeDirStr != nullptr);

    return pHomeDirStr;
}

int Shell::run() {
    Parser parser;
    std::string line;

    /* The main logic of the shell, keep parsing commands until we get exit and
     * run each command. */
    while (true) {
        std::cout << m_prompt << std::flush;
        m_history_idx = m_history.size();
        line = getLineRaw(m_prompt);
        if (!line.empty() && (m_history.empty() || line != m_history.back())) {
            m_history.push_back(line);
        }

        if (line == "exit") {
            break;
        }

        auto commands = parser.parse(line);

        for (const auto& cmd : commands) {
            execute(cmd);
        }
    }

    return 0;
}

int Shell::execute(const Command& cmd) {
    /* Check if the command is a built in command, if it's not, execute it from
     * /bin. */
    auto it = m_builtinMap.find(cmd.getExecutable());
    if (it != m_builtinMap.end()) {
        return it->second(*this, cmd);
    }

    else {
        executeExternalCmd(cmd);
    }

    return 0;
}

int Shell::executeExternalCmd(const Command& cmd) {
    /* We now need to execute an external command. We start with
     * assuming each executable is in /bin.
     * For each external cmd, we start a new process and run it using execve().
     */
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork() failed");
        return 1;
    }

    if (pid == 0) {
        /* Child process code, run execve(). */
        string executable = cmd.getExecutable();
        if (executable[0] != '/') {
            /* We were given a relative path, look for the executable in each
             * directory of PATH. */
            executable = findExecutableInPath(executable);
            if (executable.empty()) {
                exit(1);
            }
        }
        auto args = cmd.getArgsAsCharVec();
        execv(executable.c_str(), const_cast<char* const*>(args.data()));
        perror("Execv failed");
        exit(EXIT_FAILURE);
    } else {
        /* Parent process, wait for the child. */
        int status;
        int res = waitpid(pid, &status, 0);
        if (res < 0) {
            perror("waitpid failed");
            return 1;
        }
    }

    return 0;
}

string Shell::findExecutableInPath(string executable) {
    for (const string& dir : m_path) {
        string path = dir + "/" + executable;
        int res = access(path.c_str(), X_OK);
        if (res == 0) {
            return path;
        }
        /* access(2) failed. Check the reason. */
        if (errno == ENOENT) {
            /* If the file does not exist in this directory, check the next
             * directory in PATH. */
            continue;
        }

        /* Else, print the error and exit. */
        perror("sash");
        return "";
    }

    /* If errno wasn't ENOENT, print it. Else print a custom error message. */
    if (errno != ENOENT) {
        perror("sash");
    } else {
        cerr << "sash: command not found" << endl;
    }

    return "";
}
