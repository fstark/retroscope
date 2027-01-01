#pragma once

#include <exception>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "data/datasource.h"
#include "file/file_visitor.h"
#include "hfs/hfs_writer.h"

/**
 * Takes one application out of a large disk, with its folder, and makes a small disk of it.
 *
 * The folder becomes the disk. An application that isn't in a folder comes from a floppy: then the whole
 * floppy is copied, byte for byte.
 */
class extractor_t : public file_visitor_t
{
    std::string path_; ///< The exact file or folder, as "apps --places" shows it. If empty, each file visited is wanted
    bool is_alone_;    ///< Take the file without its folder

    std::set<std::string> places_; ///< What was asked matches all this, but only one can be extracted
    hfs_item_t root_;              ///< The content of the new disk
    std::string name_;             ///< Its name
    std::string origin_;           ///< The disk or archive that it comes from
    std::shared_ptr<datasource_t> whole_disk_;

    std::exception_ptr failure_; ///< Kept for write(), as a scan goes on after a problem

    void take(std::shared_ptr<File> file, const Folder *folder);
    void copy(const std::shared_ptr<File> &file, const Folder *folder);

public:
    extractor_t(const std::string &path, bool is_alone) : path_(path), is_alone_(is_alone) {}

    void visit_file(std::shared_ptr<File> file) override;

    /** Is this about the disk or archive that the application comes from? Always true if nothing was found. */
    bool is_concerned_by(const std::string &unread_place) const;

    /**
     * Write the disk. Throws if nothing was found, or too much.
     * @param disk_name Its name for the Mac. If empty, that of the folder
     * @param free_bytes The least free space to leave on it
     */
    void write(const std::filesystem::path &to, const std::string &disk_name, uint64_t free_bytes = 0) const;
};
