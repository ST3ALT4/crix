#include "common/temp_files.h"
#include "common/unique_fd.h"

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <sys/stat.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#include <unistd.h>

namespace crix {

namespace {
// Fixed storage: a signal handler may not touch the heap. A run has a
// handful; a path that finds no free slot is only not cleaned up on cancel.
char g_paths[16][256];
std::mutex g_writing;   // for track and remove; the signal handler only reads

// Deletes what is in a folder, whoever made it, and closes `fd`. A signal
// handler may not use opendir(), which allocates: this asks the kernel itself.
void empty_folder(int fd, int depth = 0) {
#ifdef __linux__
  struct Entry {   // linux_dirent64
    uint64_t inode;
    int64_t offset;
    unsigned short size;
    unsigned char type;
    char name[1];
  };
  alignas(Entry) char buf[2048];
  for (long n; fd >= 0 && (n = syscall(SYS_getdents64, fd, buf, sizeof buf)) > 0;)
    for (long at = 0; at < n;) {
      const auto *e = reinterpret_cast<const Entry *>(buf + at);
      at += e->size;
      if (std::strcmp(e->name, ".") == 0 || std::strcmp(e->name, "..") == 0) continue;
      if (unlinkat(fd, e->name, 0) == 0 || depth >= 16) continue;
      empty_folder(openat(fd, e->name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC), depth + 1);
      unlinkat(fd, e->name, AT_REMOVEDIR);
    }
#else
  (void)depth;
#endif
  if (fd >= 0) close(fd);
}

void untrack(const std::string &path) {
  const std::lock_guard<std::mutex> lock(g_writing);
  for (auto &slot : g_paths)
    if (path == slot) slot[0] = '\0';
}

// $TMPDIR, which macOS sets for every user, or /tmp.
std::string temp_folder() {
  const char *dir = std::getenv("TMPDIR");
  std::string out = dir && *dir == '/' ? dir : "/tmp";
  while (out.size() > 1 && out.back() == '/') out.pop_back();
  return out;
}

// A path there that nothing has yet, tracked already: for the caller to create.
std::string new_temp_path(const std::string &prefix, const std::string &suffix) {
  static const char letters[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  std::random_device random;
  for (;;) {
    std::string path = temp_folder() + "/" + prefix;
    for (int i = 0; i < 12; ++i) path += letters[random() % (sizeof letters - 1)];
    path += suffix;
    if (access(path.c_str(), F_OK) == 0) continue;
    track_temp_file(path);   // before it is made: a signal may come at any moment
    return path;
  }
}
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
  untrack(path);
}

void remove_all_temp_files() {
  for (auto &slot : g_paths)
    if (slot[0] && unlink(slot) != 0) empty_folder(open(slot, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  for (int depth = 0; depth < 2; ++depth)   // folders, empty now; one may be in another
    for (auto &slot : g_paths)
      if (slot[0]) rmdir(slot);
}

TempFile TempFile::create(const std::string &prefix, const std::string &suffix) {
  TempFile file;
  const std::string path = new_temp_path(prefix, suffix);
  const UniqueFd fd(open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600));
  if (fd) file.m_path = path;
  else untrack(path);
  return file;
}

TempFile &TempFile::operator=(TempFile &&o) noexcept {
  if (this == &o) return *this;
  reset();
  m_path = std::exchange(o.m_path, {});
  return *this;
}

void TempFile::reset() {
  if (!m_path.empty()) remove_temp_file(m_path);
  m_path.clear();
}

TempDir::TempDir(const std::string &prefix) {
  const std::string path = new_temp_path(prefix, "");
  if (mkdir(path.c_str(), 0700) != 0) {
    untrack(path);
    return;
  }
  m_path = path;
  m_tracked.push_back(path);
}

TempDir::~TempDir() {
  if (m_path.empty()) return;
  std::error_code ec;
  std::filesystem::remove_all(m_path, ec);
  for (const std::string &p : m_tracked) untrack(p);
}

void TempDir::track(const std::string &path) {
  track_temp_file(path);
  m_tracked.push_back(path);
}

bool TempDir::write(const std::string &name, const std::string &text) {
  if (m_path.empty()) return false;
  if (const size_t slash = name.find('/'); slash != std::string::npos) {
    const std::string folder = m_path + "/" + name.substr(0, slash);
    track(folder);
    if (mkdir(folder.c_str(), 0700) != 0 && errno != EEXIST) return false;
  }
  track(m_path + "/" + name);
  std::ofstream file(m_path + "/" + name);
  file << text;
  file.close();
  return file.good();
}

} // namespace crix
