#ifndef CFFS_ZIP_ARCHIVE_H
#define CFFS_ZIP_ARCHIVE_H

#include "platform.h"

/* Builds a ZIP64 archive in a temporary file. Caller owns the returned FILE*. */
FILE *zip_archive_directory(const char *real_path, const char *root_name,
                            uint64_t *archive_size, char *err, size_t err_size);

#endif
