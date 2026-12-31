#pragma once

#include <filesystem>
#include <string>
#include <vector>
#include "file/file_visitor.h"

/**
 * Show every file of these disk images to the visitor. A folder is searched with its subfolders.
 * An index is shown as if it were the disks that it describes, but one inside a folder is skipped.
 * Disk images found inside a disk are opened too, at any depth.
 * What can't be read is reported with not_read(), and never stops the scan.
 */
void scan_paths(const std::vector<std::filesystem::path> &paths, file_visitor_t &visitor);

/**
 * The same for one disk image or archive.
 * @param name How to call it in the results
 */
void scan_file(const std::filesystem::path &path, const std::string &name, file_visitor_t &visitor);

/** All the files of a folder and its subfolders, sorted. Folders that can't be opened are reported. */
std::vector<std::filesystem::path> files_in(const std::filesystem::path &folder);
