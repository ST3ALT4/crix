#ifndef CRIX_UNIQUE_FD_H
#define CRIX_UNIQUE_FD_H

#include <unistd.h>
#include <utility>

namespace crix {

// A file descriptor that is closed with its owner.
class UniqueFd {
public:
  UniqueFd() = default;
  explicit UniqueFd(int fd) : m_fd(fd) {}
  ~UniqueFd() { reset(); }
  UniqueFd(UniqueFd &&o) noexcept : m_fd(o.release()) {}
  UniqueFd &operator=(UniqueFd &&o) noexcept {
    if (this != &o) reset(o.release());
    return *this;
  }
  UniqueFd(const UniqueFd &) = delete;
  UniqueFd &operator=(const UniqueFd &) = delete;

  int get() const { return m_fd; }   // -1 = none
  explicit operator bool() const { return m_fd >= 0; }
  int release() { return std::exchange(m_fd, -1); }
  void reset(int fd = -1) {
    const int old = std::exchange(m_fd, fd);
    if (old >= 0) ::close(old);
  }

private:
  int m_fd = -1;
};

} // namespace crix

#endif // CRIX_UNIQUE_FD_H
