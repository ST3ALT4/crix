#include "common/temp_files.h"

#include <cerrno>
#include <fcntl.h>
#include <mutex>
#include <random>
#include <cstring>
#include <unistd.h>

namespace crix {

namespace {
// Fixed storage: a signal handler may not touch the heap. A run has a
// handful; a path that finds no free slot is only not cleaned up on cancel.
char g_paths[16][256];
std::mutex g_writing;   // for track and remove; the signal handler only reads
}

std::string new_temp_path(const std::string &prefix, const std::string &suffix) {
  static const char letters[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  std::random_device random;
  for (;;) {
    std::string path = "/tmp/" + prefix;
    for (int i = 0; i < 12; ++i) path += letters[random() % (sizeof letters - 1)];
    path += suffix;
    if (access(path.c_str(), F_OK) == 0) continue;
    track_temp_file(path);   // before it is made: a signal may come at any moment
    return path;
  }
}

std::string make_temp_file(const std::string &prefix, const std::string &suffix) {
  const std::string path = new_temp_path(prefix, suffix);
  const int fd = open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
  if (fd < 0) {
    if (errno != EEXIST) remove_temp_file(path);
    return "";
  }
  close(fd);
  return path;
}

void track_temp_file(const std::string &path) {
  if (path.empty() || path.size() >= sizeof g_paths[0]) return;
  const std::lock_guard<std::mutex> lock(g_writing);
  for (auto &slot : g_paths) {
    if (slot[0]) continue;
    std::memcpy(slot + 1, path.c_str() + 1, path.size());   // first byte last: it marks the slot as used
    slot[0] = path[0];
    return;
  }
}

void remove_temp_file(const std::string &path) {
  unlink(path.c_str());
  const std::lock_guard<std::mutex> lock(g_writing);
  for (auto &slot : g_paths)
    if (path == slot) slot[0] = '\0';
}

void remove_all_temp_files() {
  for (auto &slot : g_paths)
    if (slot[0]) unlink(slot);
  for (auto &slot : g_paths)   // folders, empty now
    if (slot[0]) rmdir(slot);
}

} // namespace crix
