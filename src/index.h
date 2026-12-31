#pragma once

#include <filesystem>
#include <string>
#include "file/file_visitor.h"

/**
 * An index has all that we know about the files of a folder of disks and archives, without the files
 * themselves. It is a text file, with one line of JSON for each thing:
 *
 *   {"retroscope_index":1}                               the first line, with the version of the format
 *   {"source":"Games/a.hda","size":1,"modified":1}       a disk or an archive in the folder
 *   {"image":...}                                        a file in it, as "list --json" shows it
 *   {"not_read":"where","why":"..."}                     something in it that couldn't be read
 */

struct index_options_t
{
    bool download = false;       ///< Read the files that are only in the cloud, which downloads them
    bool retry = false;          ///< Read again the disks and archives that had something unreadable
    bool remove_missing = false; ///< Forget the disks that aren't in the folder
};

/** Make or update the index of a folder. Disks that didn't change aren't read again. */
void update_index(const std::filesystem::path &folder, const std::filesystem::path &index, const index_options_t &options);

/** Does this file start as an index does? */
bool is_index(const std::filesystem::path &path);

/** Show every file of the index to the visitor. Their contents can't be read. */
void read_index(const std::filesystem::path &path, file_visitor_t &visitor);
