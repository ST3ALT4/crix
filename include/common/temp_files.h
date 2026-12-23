#ifndef CRIX_TEMP_FILES_H
#define CRIX_TEMP_FILES_H

#include <string>

namespace crix {

// Files to delete if a run is cancelled by a signal before it can tidy up.
void track_temp_file(const std::string &path);
// Deletes the file and stops tracking it.
void remove_temp_file(const std::string &path);
// Deletes every tracked file. Safe in a signal handler.
void remove_all_temp_files();

} // namespace crix

#endif // CRIX_TEMP_FILES_H
