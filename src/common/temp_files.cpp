#include "common/temp_files.h"

#include <cstring>
#include <unistd.h>

namespace crix {

namespace {
// Fixed storage: a signal handler may not touch the heap. A run has a
// handful; a path that finds no free slot is only not cleaned up on cancel.
char g_paths[16][256];
}

void track_temp_file(const std::string &path) {
  if (path.empty() || path.size() >= sizeof g_paths[0]) return;
  for (auto &slot : g_paths) {
    if (slot[0]) continue;
    std::memcpy(slot + 1, path.c_str() + 1, path.size());   // first byte last: it marks the slot as used
    slot[0] = path[0];
    return;
  }
}

void remove_temp_file(const std::string &path) {
  unlink(path.c_str());
  for (auto &slot : g_paths)
    if (path == slot) slot[0] = '\0';
}

void remove_all_temp_files() {
  for (auto &slot : g_paths)
    if (slot[0] && unlink(slot) != 0) rmdir(slot);   // a folder is tracked after its files
}

} // namespace crix
