#ifndef CRIX_TEMP_FILES_H
#define CRIX_TEMP_FILES_H

#include <string>
#include <utility>
#include <vector>

namespace crix {

// Files in $TMPDIR or /tmp. Their owner deletes them; they are also tracked, so that a
// signal handler can delete them when crix is stopped in the middle of a run.

// A file only the user can read, deleted with its owner.
class TempFile {
public:
  TempFile() = default;   // no file
  ~TempFile() { reset(); }
  TempFile(TempFile &&o) noexcept : m_path(std::exchange(o.m_path, {})) {}
  TempFile &operator=(TempFile &&o) noexcept;
  TempFile(const TempFile &) = delete;
  TempFile &operator=(const TempFile &) = delete;

  // A new, empty file; none if it cannot be made.
  static TempFile create(const std::string &prefix, const std::string &suffix = "");

  explicit operator bool() const { return !m_path.empty(); }
  const std::string &path() const { return m_path; }
  void reset();

private:
  std::string m_path;
};

// A folder only the user can open, deleted with its owner and all that is in it.
class TempDir {
public:
  explicit TempDir(const std::string &prefix);
  ~TempDir();
  TempDir(const TempDir &) = delete;
  TempDir &operator=(const TempDir &) = delete;

  explicit operator bool() const { return !m_path.empty(); }
  const std::string &path() const { return m_path; }
  // Writes a file ("Cargo.toml", "src/main.rs"), with the folder it is in. False on failure.
  bool write(const std::string &name, const std::string &text);

private:
  void track(const std::string &path);

  std::string m_path;
  std::vector<std::string> m_tracked;
};

// The store behind them.
void track_temp_file(const std::string &path);
// Deletes the file and stops tracking it.
void remove_temp_file(const std::string &path);
// Deletes every tracked file, and every tracked folder (on Linux with all that
// is in it, elsewhere only if TempDir wrote it all). Safe in a signal handler.
void remove_all_temp_files();

} // namespace crix

#endif // CRIX_TEMP_FILES_H
