#pragma once

#include <filesystem>
#include <vector>
#include "file/file_visitor.h"

/**
 * Show every file of these disk images to the visitor. A folder is searched with its subfolders.
 * Disk images found inside a disk are opened too, at any depth.
 * What can't be read is reported with not_read(), and never stops the scan.
 */
void scan_paths(const std::vector<std::filesystem::path> &paths, file_visitor_t &visitor);
