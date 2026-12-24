#include "runtime/pipe_stream.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <unistd.h>
#include <utility>

PipeStream::PipeStream(crix::UniqueFd read_end, crix::UniqueFd write_end)
    : m_read_end(std::move(read_end)), m_write_end(std::move(write_end)) {}

size_t PipeStream::read(void *buffer, size_t n) {
  const std::lock_guard<std::mutex> lock(m_reading);
  while (m_at == m_end) {
    // The timeout notices close(): a child of the adapter may keep the pipe open.
    pollfd p = {m_read_end.get(), POLLIN, 0};
    const int ready = m_closed ? -1 : poll(&p, 1, 50);
    if (ready == 0 || (ready < 0 && !m_closed && errno == EINTR)) continue;
    const ssize_t got = ready < 0 ? 0 : ::read(m_read_end.get(), m_buffer, sizeof m_buffer);
    if (got < 0 && errno == EINTR) continue;
    if (got <= 0) {
      m_closed = true;   // the adapter is gone: nothing will come
      return 0;
    }
    m_at = 0;
    m_end = static_cast<size_t>(got);
  }
  n = std::min(n, m_end - m_at);
  std::memcpy(buffer, m_buffer + m_at, n);
  m_at += n;
  return n;
}

bool PipeStream::write(const void *buffer, size_t n) {
  const std::lock_guard<std::mutex> lock(m_writing);
  const char *at = static_cast<const char *>(buffer);
  while (n > 0) {
    if (m_closed) return false;
    const ssize_t put = ::write(m_write_end.get(), at, n);
    if (put < 0 && errno == EINTR) continue;
    if (put <= 0) return false;
    at += put;
    n -= static_cast<size_t>(put);
  }
  return true;
}
