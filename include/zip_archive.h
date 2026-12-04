#ifndef CFFS_ZIP_ARCHIVE_H
#define CFFS_ZIP_ARCHIVE_H

#include "platform.h"

/* Builds a ZIP64 archive in a temporary file. Caller owns the returned FILE*. */
FILE *zip_archive_directory(const char *real_path, const char *root_name,
                            uint64_t *archive_size, char *err, size_t err_size);

/* Archives multiple top-level files/directories (e.g. a multi-select batch).
 * zip_names[i] is the entry name inside the archive (leaf name, dirs end with
 * '/'). Each item is containment-checked against its own canonical root. */
FILE *zip_archive_selection(const char **real_paths, const char **zip_names,
                            const bool *is_dir, const int64_t *mtimes, size_t n,
                            uint64_t *archive_size, char *err, size_t err_size);

#endif
