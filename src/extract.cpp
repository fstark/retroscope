#include "extract.h"

#include "file/disk.h"
#include "file/file.h"
#include "file/folder.h"
#include "utils.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <fstream>
#include <iostream>
#include <stdexcept>

//  An application at the top of a larger disk than this isn't there with its own files only
static const uint64_t largest_floppy = 2880 * 512;

static std::string path_of(const Folder *folder)
{
    std::string path;
    for (; folder; folder = folder->parent())
        path = path.empty() ? folder->name() : folder->name() + ":" + path;
    return path;
}

//  The desktop file of a disk is about that disk: the Finder makes a new one
static bool is_desktop_file(const File &file)
{
    return (file.type() == "FNDR" && file.creator() == "ERIK") || file.creator() == "DMGR";
}

static hfs_item_t item_from_file(File &file)
{
    hfs_item_t item;
    item.name = file.raw_name();
    item.details = file.finder_details();
    item.created = file.created();
    item.modified = file.modified();
    if (file.data_size())
        item.data = file.read_data_all();
    if (file.rsrc_size())
        item.rsrc = file.read_rsrc_all();
    if (item.data.size() != file.data_size() || item.rsrc.size() != file.rsrc_size())
        throw std::runtime_error("it is cut short");
    return item;
}

static hfs_item_t item_from_folder(const Folder &folder)
{
    hfs_item_t item;
    item.is_folder = true;
    item.name = folder.raw_name();
    item.details = folder.finder_details();
    item.created = folder.created();
    item.modified = folder.modified();
    for (const auto &file : folder.files())
        if (folder.parent() || !is_desktop_file(*file))
        {
            try
            {
                item.children.push_back(item_from_file(*file));
            }
            catch (const std::exception &error)
            {
                throw std::runtime_error(std::format("nothing extracted, as \"{}\" can't be read: {}", file->name(), error.what()));
            }
        }
    for (const auto &inner : folder.folders())
        item.children.push_back(item_from_folder(*inner));
    return item;
}

void extractor_t::take(std::shared_ptr<File> file, const Folder *folder)
{
    auto place = (folder ? path_of(folder) : path_of(file->parent()) + ":" + file->name()) + " in " + file->disk()->path();
    if (!places_.insert(place).second || places_.size() > 1)
        return;
    origin_ = file->disk()->path();
    try
    {
        copy(file, folder);
    }
    catch (...)
    {
        failure_ = std::current_exception();
    }
}

void extractor_t::copy(const std::shared_ptr<File> &file, const Folder *folder)
{
    if (!folder)
    {
        name_ = file->raw_name();
        root_.is_folder = true;
        root_.children.push_back(item_from_file(*file));
        //  Its place in its old window means nothing: the Finder will choose
        auto &info = root_.children[0].details.info;
        info[8] &= ~1;                              // "has been seen by the Finder"
        std::fill(info.begin() + 10, info.begin() + 14, 0); // position
        return;
    }

    name_ = folder->raw_name();
    auto source = file->disk()->source();
    if (!folder->parent() && source)
    {
        if (path_.empty() && source->size() > largest_floppy)
            throw std::runtime_error(std::format("{} isn't in a folder of its own, but at the top of a disk of {} MB. "
                                                 "--alone takes only this file, --path=\"{}\" takes the whole disk",
                                                 file->name(), source->size() >> 20, folder->name()));
        whole_disk_ = source;
        return;
    }
    root_ = item_from_folder(*folder);
}

void extractor_t::visit_file(std::shared_ptr<File> file)
{
    if (path_.empty())
        return take(file, is_alone_ ? nullptr : file->parent());

    if (path_of(file->parent()) + ":" + file->name() == path_)
        return take(file, nullptr);
    for (const Folder *folder = file->parent(); folder; folder = folder->parent())
        if (path_of(folder) == path_)
            return take(file, folder);
}

bool extractor_t::is_concerned_by(const std::string &unread_place) const
{
    return places_.empty() || unread_place.starts_with(origin_);
}

static void count(const hfs_item_t &item, size_t &files, uint64_t &bytes)
{
    files += !item.is_folder;
    bytes += item.data.size() + item.rsrc.size();
    for (const auto &child : item.children)
        count(child, files, bytes);
}

void extractor_t::write(const std::filesystem::path &to, const std::string &disk_name, int free_mb) const
{
    if (places_.empty())
        throw std::runtime_error("nothing found to extract");
    if (places_.size() > 1)
    {
        std::string message = "this is in more than one place. Choose one with --path:";
        for (const auto &place : places_)
            message += "\n    " + place;
        throw std::runtime_error(message);
    }
    if (failure_)
        std::rethrow_exception(failure_);
    if (std::filesystem::exists(to))
        throw std::runtime_error(to.string() + " is already there");

    std::vector<uint8_t> image;
    std::string what = "the whole disk, as it is";
    if (whole_disk_)
    {
        if (!disk_name.empty() || free_mb)
            throw std::runtime_error("this is a whole disk, that is copied as it is: --disk-name and --free can't change it");
        auto block = whole_disk_->read_block(0, whole_disk_->size());
        auto start = static_cast<const uint8_t *>(block.data());
        image.assign(start, start + block.size());
    }
    else
    {
        size_t files = 0;
        uint64_t bytes = 0;
        count(root_, files, bytes);
        what = std::format("{} files, {} KB", files, (bytes + 1023) / 1024);
        image = make_hfs_disk(disk_name.empty() ? name_ : disk_name, root_, uint64_t(free_mb) << 20);
    }

    std::ofstream file(to, std::ios::binary);
    file.write(reinterpret_cast<const char *>(image.data()), image.size());
    file.close();
    if (!file)
        throw std::runtime_error("cannot write " + to.string());
    std::cout << std::format("{}: {}, from {}\n", to.string(), what, *places_.begin());
}
