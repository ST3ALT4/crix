#include "runtime/live_locals.h"
#include "static/fact_extractor.h"

#include <algorithm>
#include <cctype>
#include <sstream>

// Sizes in "[m][n + 1][26]" that are not literals.
static int variable_sizes(const std::string &l, size_t i) {
  int n = 0;
  while (i < l.size() && l[i] == '[') {
    int depth = 0;
    bool word = false;
    for (; i < l.size(); ++i) {
      depth += l[i] == '[' ? 1 : l[i] == ']' ? -1 : 0;
      word |= std::isalpha(static_cast<unsigned char>(l[i])) != 0;
      if (depth == 0) break;
    }
    n += word;
    ++i;
  }
  return n;
}

LiveLocals::LiveLocals(const ProgramGraph *graph, bool only_known) {
  if (!graph) return;
  if (only_known)
    for (const auto &s : graph->symbols) m_known.insert(s.name);
  if (!m_known.empty()) m_known.insert("self");
  std::vector<std::string> lines;
  std::stringstream text(graph->source);
  for (std::string l; std::getline(text, l);) lines.push_back(l);
  for (const auto &s : graph->symbols) {
    if (s.function < 0 || s.param || s.def_line < 0 || s.kind != 13) continue;
    Local &v = m_locals[graph->symbols[static_cast<size_t>(s.function)].name][s.name];
    if (v.line < 0 || s.def_line + 1 < v.line) {   // the first of several scopes
      v.line = s.def_line + 1;
      v.col = s.def_col;
    }
    // name[expr] with a non-literal size
    if (static_cast<size_t>(s.def_line) < lines.size() && s.def_col >= 0) {
      const std::string &l = lines[static_cast<size_t>(s.def_line)];
      size_t i = static_cast<size_t>(s.def_col) + s.name.size();
      while (i < l.size() && l[i] == ' ') ++i;
      if (i < l.size() && l[i] == '[') {
        const size_t end = l.find_first_of("=;", i);
        for (size_t k = i; k < std::min(end, l.size()); ++k) v.vla |= std::isalpha(static_cast<unsigned char>(l[k])) != 0;
        v.sizes = variable_sizes(l, i);
      }
    }
  }
  for (const auto &s : graph->symbols)
    if (s.function >= 0 && s.param) m_params[graph->symbols[static_cast<size_t>(s.function)].name].push_back(s.name);
}

void LiveLocals::enter(const std::vector<dap::StackFrame> &stack) {
  const size_t depth = stack.size();
  if (m_locals.empty()) return;
  while (m_frames.size() > depth) m_frames.pop_back();
  m_frames.resize(depth);
  const bool stayed = m_last_depth == depth;
  m_last_depth = depth;
  m_at.clear();
  for (size_t i = 0; i < std::min<size_t>(2, depth); ++i) {
    const std::string fn = facts::base_function_name(stack[i].name);
    const int line = static_cast<int>(stack[i].line);
    Frame &f = m_frames[depth - 1 - i];   // outermost first
    if (f.function != fn) f = {fn, {}, 0};
    auto it = m_locals.find(fn);
    if (it != m_locals.end())
      for (const auto &[name, v] : it->second)
        // past its line, or stopped again on it without leaving (a one-line loop)
        if (line > v.line || (i == 0 && stayed && f.last_line == line && line == v.line)) f.live.insert(name);
    if (i == 0) f.last_line = line;
    m_at.push_back(depth - 1 - i);
  }
}

int LiveLocals::first_vla_size(size_t frame, const std::string &name) const {
  const Local *v = find(frame, name);
  if (!v || !v->sizes) return -1;
  int before = 0;
  for (const auto &[n, o] : m_locals.at(m_frames[m_at[frame]].function))
    if (o.line < v->line || (o.line == v->line && o.col < v->col)) before += o.sizes;
  return before;
}

bool LiveLocals::is_live(size_t frame, const std::string &name) const {
  if (!m_known.empty() && !m_known.count(name.substr(0, name.find(" @ ")))) return false;
  const Local *v = find(frame, name);
  return !v || m_frames[m_at[frame]].live.count(name) > 0;
}

bool LiveLocals::must_read_by_name(size_t frame, std::vector<std::string> &names) const {
  if (frame >= m_at.size()) return false;
  const Frame &f = m_frames[m_at[frame]];
  auto it = m_locals.find(f.function);
  if (it == m_locals.end()) return false;
  bool pending = false;
  for (const auto &[name, v] : it->second) pending |= v.vla && !f.live.count(name);
  if (!pending) return false;
  auto p = m_params.find(f.function);
  if (p != m_params.end()) names = p->second;
  names.insert(names.end(), f.live.begin(), f.live.end());
  return true;
}

const LiveLocals::Local *LiveLocals::find(size_t frame, const std::string &name) const {
  if (frame >= m_at.size()) return nullptr;
  auto it = m_locals.find(m_frames[m_at[frame]].function);
  if (it == m_locals.end()) return nullptr;
  auto v = it->second.find(name.substr(0, name.find(" @ ")));
  return v == it->second.end() ? nullptr : &v->second;
}
