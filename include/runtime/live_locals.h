#ifndef CRIX_LIVE_LOCALS_H
#define CRIX_LIVE_LOCALS_H

#include "static/program_graph.h"

#include <dap/protocol.h>

#include <map>
#include <set>
#include <string>
#include <vector>

// Which locals of the two innermost frames have been initialized. Debuggers
// list every local of a C / C++ / Rust scope from its first line on; until the
// declaration runs it holds whatever was on the stack: a pointer to nowhere, a
// vector of 4 billion elements, or a variable-length array of random size that
// makes lldb allocate gigabytes just to list it.
class LiveLocals {
public:
  // `only_known`: hide locals that are not in the source (Rust's `for` and
  // `println!` expand to some named iter and args).
  LiveLocals(const ProgramGraph *graph, bool only_known);

  // Call at every recorded stop, before reading variables.
  void enter(const std::vector<dap::StackFrame> &stack);

  // clang keeps the sizes of a function's variable-length arrays in hidden
  // variables __vla_expr0, 1, ... in declaration order. The number of the first
  // one of `name`, -1 if unknown.
  int first_vla_size(size_t frame, const std::string &name) const;

  bool is_live(size_t frame, const std::string &name) const;

  // True while the frame has a variable-length array that is not declared yet:
  // listing its locals would read the array's random size, so read the
  // initialized ones by name instead.
  bool must_read_by_name(size_t frame, std::vector<std::string> &names) const;

private:
  struct Local { int line = -1, col = 0; bool vla = false; int sizes = 0; };
  struct Frame { std::string function; std::set<std::string> live; int last_line = 0; };

  const Local *find(size_t frame, const std::string &name) const;

  std::set<std::string> m_known;
  std::map<std::string, std::map<std::string, Local>> m_locals;   // function -> local -> declaration
  std::map<std::string, std::vector<std::string>> m_params;
  std::vector<Frame> m_frames;                                    // outermost first
  std::vector<size_t> m_at;                                       // m_frames index of stack frame 0, 1
  size_t m_last_depth = 0;
};

#endif // CRIX_LIVE_LOCALS_H
