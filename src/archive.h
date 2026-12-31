#pragma once

#include <memory>
#include <string>
#include "data/datasource.h"

class Folder;

/**
 * Open an archive (StuffIt, Compact Pro, BinHex...) with the `unar` program.
 * Archives inside this one are left as files.
 * @param source The archive
 * @param name The name of the folder to return
 * @param is_mac_archive True if the names in it are in the Mac's own character set
 * @return The files, or nullptr if `unar` isn't installed or can't open the archive
 */
std::shared_ptr<Folder> open_archive(datasource_t &source, const std::string &name, bool is_mac_archive);

/** Is the `unar` program there? */
bool can_open_archives();
