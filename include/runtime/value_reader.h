#ifndef CRIX_VALUE_READER_H
#define CRIX_VALUE_READER_H

// Turns what a debug adapter says about a variable into a RuntimeValue.

#include "common/trace_model.h"

#include <dap/protocol.h>
#include <dap/session.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

// Without the adapter's grouping entries and Python's functions, classes and modules.
std::vector<dap::Variable> real_variables(const std::vector<dap::Variable> &vars);

// The value with its children: two levels, and further along lists and trees.
// `rust`: unwrap Option / Box / Rc / RefCell to the node they hold.
RuntimeValue read_variable(dap::Session *session, const dap::Variable &v, bool rust);

// A global. Its arrays are as large as the largest input allowed ("int dist[200005]"),
// and mostly unused: only the part that is in use is kept, and `total` says how many
// there are. `used`: the most elements this global ever used, per nesting level.
RuntimeValue read_global(dap::Session *session, int64_t frame_id, const dap::Variable &v, bool rust, std::vector<size_t> &used);

// A multi-dimensional variable-length array ("int[3][]"), to read with read_vla_grid().
bool is_vla_grid(const std::string &type);

// lldb forgets all but one size of "int f[m][n]" and shows rows from the wrong
// addresses. Rebuild it from the sizes clang recorded (`size_of(k)`: the k-th
// non-literal one) and the memory itself (`memory(command)`: what lldb prints for
// this command at the array's address; the DAP request for memory needs LLVM 20).
// Leaves `rv` empty when in doubt.
void read_vla_grid(const std::string &type, const std::function<long long(int)> &size_of,
                   const std::function<std::string(const std::string &)> &memory, RuntimeValue &rv);

// What `callee` returned to the frame we are now stopped in; "" if unknown.
// `types`: return type of each function of the program (not used for Python).
std::string read_return_value(dap::Session *session, int64_t frame_id, const std::string &callee,
                              bool is_python, const std::map<std::string, std::string> &types);

#endif // CRIX_VALUE_READER_H
