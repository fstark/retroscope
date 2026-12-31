#pragma once

#include <memory>
#include <string>
#include "data/datasource.h"

class File;

/**
 * Open a disk image of DiskCopy 6 (NDIF): the data fork has the blocks, often compressed, and a
 * 'bcem' resource says where each one goes.
 * @return The disk, or nullptr if the file isn't such an image
 * @throws std::runtime_error if it is one, but can't be read
 */
std::shared_ptr<datasource_t> open_ndif_image(const File &file, const std::string &description);
