#ifndef CRIX_TEMP_FILES_H
#define CRIX_TEMP_FILES_H

#include <string>

namespace crix {

// A path in /tmp that nothing has yet, tracked already: for the caller to create.
std::string new_temp_path(const std::string &prefix, const std::string &suffix = "");
// The same, as an empty file only the user can read; "" if it cannot be made.
std::string make_temp_file(const std::string &prefix, const std::string &suffix = "");
// Files to delete if a run is cancelled by a signal before it can tidy up.
void track_temp_file(const std::string &path);
// Deletes the file and stops tracking it.
void remove_temp_file(const std::string &path);
// Deletes every tracked file. Safe in a signal handler.
void remove_all_temp_files();

} // namespace crix

#endif // CRIX_TEMP_FILES_H
