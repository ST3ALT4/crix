#ifndef CRIX_DOCTOR_H
#define CRIX_DOCTOR_H

#include <ostream>
#include <string>
#include <vector>

namespace crix {

// Adds the usual homes of compilers and debuggers to the end of $PATH: an editor
// started from the desktop does not have them, and Ubuntu keeps lldb-dap in a folder of its own.
void extend_path();

// A file that belongs to crix.
struct Part { std::string name, path; };

// Prints which `parts` and tools are there and the commands that install the others. False if
// `language` ("" = any) cannot be used. Lines with a command start with "  $ ".
bool print_doctor(std::ostream &out, const std::vector<Part> &parts, const std::string &language = "");

}  // namespace crix

#endif  // CRIX_DOCTOR_H
