#pragma once

#include <string>
#include <vector>

namespace dekophony::cli {

// The running executable's own path, UTF-8, or empty when the platform cannot
// report it.  Defaults are anchored here so they never depend on the CWD.
std::string executable_path();

// Command line arguments as UTF-8.  Windows hands the process UTF-16 and the
// narrow CRT would convert it through the ANSI code page, so the wide command
// line is re-parsed there; on POSIX argv is already bytes in the user's locale.
std::vector<std::string> command_line_arguments(int argc, char** argv);
void configure_console();
void binary_stdin();
bool prefers_chinese_help();

}  // namespace dekophony::cli
