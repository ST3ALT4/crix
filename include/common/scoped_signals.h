#ifndef CRIX_SCOPED_SIGNALS_H
#define CRIX_SCOPED_SIGNALS_H

#include <initializer_list>
#include <signal.h>
#include <utility>
#include <vector>

namespace crix {

// Handles these signals for as long as it lives, then puts the old handlers back.
class ScopedSignals {
public:
  ScopedSignals(std::initializer_list<int> signals, void (*handler)(int)) {
    struct sigaction now = {};
    now.sa_handler = handler;
    now.sa_flags = SA_RESTART;
    sigemptyset(&now.sa_mask);
    for (const int s : signals) {
      struct sigaction old = {};
      if (sigaction(s, &now, &old) == 0) m_old.push_back({s, old});
    }
  }
  ~ScopedSignals() {
    for (const auto &[s, old] : m_old) sigaction(s, &old, nullptr);
  }
  ScopedSignals(const ScopedSignals &) = delete;
  ScopedSignals &operator=(const ScopedSignals &) = delete;

private:
  std::vector<std::pair<int, struct sigaction>> m_old;
};

} // namespace crix

#endif // CRIX_SCOPED_SIGNALS_H
