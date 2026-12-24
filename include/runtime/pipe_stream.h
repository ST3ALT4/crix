#ifndef CRIX_PIPE_STREAM_H
#define CRIX_PIPE_STREAM_H

#include "common/unique_fd.h"

#include <dap/io.h>

#include <atomic>
#include <cstddef>
#include <mutex>

// The debug adapter's stdin and stdout for cppdap. cppdap's own dap::file()
// frees the stream in close() while its reader thread may still be reading,
// which corrupts the heap now and then; here close() only ends the reading,
// and the descriptors are closed with the object.
class PipeStream : public dap::ReaderWriter {
public:
  PipeStream(crix::UniqueFd read_end, crix::UniqueFd write_end);
  PipeStream(const PipeStream &) = delete;
  PipeStream &operator=(const PipeStream &) = delete;

  bool isOpen() override { return !m_closed; }
  void close() override { m_closed = true; }
  size_t read(void *buffer, size_t n) override;   // 0 = closed, by either side
  bool write(const void *buffer, size_t n) override;

private:
  const crix::UniqueFd m_read_end, m_write_end;
  std::atomic<bool> m_closed{false};
  std::mutex m_reading, m_writing;
  char m_buffer[65536];   // cppdap asks for a few bytes at a time
  size_t m_at = 0, m_end = 0;
};

#endif // CRIX_PIPE_STREAM_H
