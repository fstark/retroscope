#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "file/finder_details.h"

/** A file or a folder to write. */
struct hfs_item_t
{
    std::string name; ///< In UTF-8
    bool is_folder = false;
    finder_details_t details;
    uint32_t created = 0, modified = 0;
    std::vector<uint8_t> data, rsrc;
    std::vector<hfs_item_t> children;
};

/**
 * Make an HFS disk without a partition map, as a floppy is: 800K or 1440K if that is enough, or just large
 * enough. Some space stays free, as the Finder adds its own files.
 * Names that HFS can't have are changed, with a message.
 * @param name Name of the disk
 * @param root Its content. Its own name isn't used, but its window and dates are those of the disk
 * @param free_bytes Leave at least this for the applications, that write their own files
 */
std::vector<uint8_t> make_hfs_disk(const std::string &name, const hfs_item_t &root, uint64_t free_bytes = 0);
