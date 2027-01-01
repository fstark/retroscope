#include "scan.h"

#include "archive.h"
#include "data/apm_datasource.h"
#include "data/bin_datasource.h"
#include "data/dc42_datasource.h"
#include "data/file_datasource.h"
#include "data/fork_datasource.h"
#include "data/ndif_datasource.h"
#include "file/file.h"
#include "file/folder.h"
#include "index.h"
#include "partition.h"
#include "report.h"
#include "split_archive.h"
#include "utils.h"

#include <algorithm>
#include <cstring>
#include <string_view>
#include <unistd.h>

using source_t = std::shared_ptr<datasource_t>;

//  An image in an image in an image is as deep as it gets. This only stops a file made to loop.
static const int max_depth = 8;

//  The disks inside a source: a CD-ROM or DiskCopy file is unwrapped, a partition map is followed.
static void expand_source(const source_t &source, std::vector<source_t> &result, int depth = 0)
{
    if (depth < max_depth)
    {
        for (auto unwrap : {make_bin_datasource, make_dc42_datasource})
        {
            auto inner = unwrap(source);
            if (inner != source)
                return expand_source(inner, result, depth + 1);
        }

        auto partitions = make_apm_datasource(source);
        if (!partitions.empty())
        {
            for (auto &partition : partitions)
                expand_source(partition, result, depth + 1);
            return;
        }
    }
    result.push_back(source);
}

//  The name of a format that holds files, but that we can't open. Empty if we don't know it.
static std::string closed_format(datasource_t &source, const std::string &name, const std::string &type)
{
    auto block = source.read_block(0, std::min<uint64_t>(source.size(), 2048));
    std::string_view head(static_cast<const char *>(block.data()), block.size());
    auto has = [&](size_t at, std::string_view mark) { return head.size() >= at + mark.size() && head.substr(at, mark.size()) == mark; };

    if (has(0, "StuffIt (c)1997-"))
        return "StuffIt 5 archive";
    if (has(10, "rLau"))
        return "StuffIt archive";
    if (has(0, "PMag") || has(0, "PMa4"))
        return "PackIt archive";
    //  Compact Pro starts with 1, the number of the volume, 2 bytes, and where its directory is.
    //  A file on our own computer has no type.
    bool has_directory = has(0, "\x01\x01") && head.size() >= 8 && be32(reinterpret_cast<const uint8_t *>(head.data()) + 4) < source.size();
    if (type == "PACT" || ((type == "APPL" || type.empty()) && has_directory))
        return "Compact Pro archive";
    if (has(0, "SVCT") || has(0, "VISE"))
        return "Installer VISE archive";
    if (has(0, "\x3A\xF1"))
        return "installer in several parts, made with StuffIt InstallerMaker";
    if (type == "DDAR" || has(0, std::string_view("\xAB\xCD\x00\x54", 4)))
        return "DiskDoubler archive";
    if (has(0, "PK\x03\x04"))
        return "Zip archive";
    if (has(0, "\x1F\x8B"))
        return "gzip file";
    if (head.find("(This file must be converted with BinHex") != std::string_view::npos)
        return "BinHex file";
    if (type == "Part")
        return "part of a split StuffIt archive";
    if (type == "SIT!" || type == "SITD" || type == "SIT5" || type == "SIT2" || type == "SITX")
        return "StuffIt archive of an unknown kind";
    if (has(1024, "H+") || has(1024, "HX") || has(1024 + 0x7C, "H+"))
        return "HFS Plus disk";
    if (type == "dImg" || type == "dimg" || type == "DDim" || type == "rohd" || type == "hdrv")
        return "disk image, compressed or of an unknown kind";

    //  An installer that keeps its files in a way that we don't know
    const uint64_t large = 30000;
    bool is_installer = has_case_insensitive_substring(name, "instal") || has_case_insensitive_substring(name, ".sea");
    if (is_installer && source.size() >= large && type != "TEXT" && type != "PICT")
        return "installer of an unknown kind";
    return "";
}

//  What one scan_file() needs all along
struct scan_t
{
    file_visitor_t &visitor;
    split_archives_t split_archives = {};
};

static void scan_folder(const std::shared_ptr<Folder> &folder, const std::string &where, scan_t &scan, int depth);

//  Returns false if there is no Mac disk in the source
static bool scan_disks(const source_t &source, scan_t &scan, int depth)
{
    std::vector<source_t> disks;
    expand_source(source, disks);

    bool found = false;
    for (auto &disk : disks)
    {
        try
        {
            auto partition = partition_t::create(disk);
            if (!partition)
            {
                if (disk != source && disk->size() >= 2048 && closed_format(*disk, "", "") == "HFS Plus disk")
                    not_read(disk->description(), "HFS Plus disk");
                continue;
            }
            found = true;
            auto root = partition->get_root_folder();
            visit_folder(root, scan.visitor);
            scan_folder(root, source->description() + " > " + root->name(), scan, depth);
        }
        catch (const std::exception &error)
        {
            found = true;
            not_read(disk->description(), std::string("damaged disk: ") + error.what());
        }
    }
    return found;
}

//  Open a file, whether it is on our computer or on a Mac disk, if it is a disk image or an archive.
//  image is the disk that it contains, if that isn't simply its bytes.
static void scan_inside(const source_t &source, const source_t &image, const std::string &name, const std::string &type, bool must_be_known, scan_t &scan, int depth)
{
    if (depth > max_depth)
        return not_read(source->description(), "too many disks inside each other");
    if (is_archive_part(*source))
    {
        //  Its other parts can be anywhere on the same disk, or on other floppies inside the same file
        if (auto archive = scan.split_archives.add(source))
            scan_inside(archive, nullptr, split_archive_name(*source), "", true, scan, depth + 1);
        return;
    }
    if (scan_disks(image ? image : source, scan, depth))
        return;

    auto format = source->size() ? closed_format(*source, name, type) : "empty file";
    if ((format.ends_with("archive") && !format.starts_with("Installer VISE")) || format.ends_with("BinHex file") || format.starts_with("gzip"))
    {
        bool is_mac_archive = !format.starts_with("Zip") && !format.starts_with("gzip");
        if (auto root = open_archive(*source, name, is_mac_archive))
        {
            visit_folder(root, scan.visitor);
            return scan_folder(root, source->description(), scan, depth);
        }
        format += can_open_archives() ? ", that unar can't open" : ", that needs the unar program";
    }
    if (!format.empty() || must_be_known)
        not_read(source->description(), format.empty() ? "not a Mac disk" : format);
}

//  Look for disk images and archives among the files of a disk
static void scan_folder(const std::shared_ptr<Folder> &folder, const std::string &where, scan_t &scan, int depth)
{
    for (const auto &file : folder->files())
    {
        if (file->data_size() == 0)
            continue;
        std::string place = where + ":" + file->name();
        try
        {
            auto image = open_ndif_image(*file, place);
            scan_inside(std::make_shared<fork_datasource_t>(file, place), image, file->name(), file->type(), false, scan, depth + 1);
        }
        catch (const std::exception &error)
        {
            not_read(place, error.what());
        }
    }
    for (const auto &subfolder : folder->folders())
        scan_folder(subfolder, where + ":" + subfolder->name(), scan, depth);
}

void scan_file(const std::filesystem::path &path, const std::string &name, file_visitor_t &visitor)
{
    scan_t scan{visitor};
    try
    {
        scan_inside(std::make_shared<file_datasource_t>(path, name), nullptr, path.filename().string(), "", true, scan, 0);
    }
    catch (const std::exception &error)
    {
        not_read(name, error.what());
    }
    scan.split_archives.report_missing();
}

std::vector<std::filesystem::path> files_in(const std::filesystem::path &folder)
{
    namespace fs = std::filesystem;
    std::vector<fs::path> files;
    std::error_code error;
    fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, error), end;
    while (!error && it != end)
    {
        std::error_code ignored;
        if (it->is_regular_file(ignored))
            files.push_back(it->path());
        else if (it->is_directory(ignored) && access(it->path().c_str(), R_OK | X_OK) != 0)
            not_read(it->path().string(), "folder without permission");
        it.increment(error);
    }
    if (error)
        not_read(folder.string(), error.message());
    std::sort(files.begin(), files.end());
    return files;
}

void scan_paths(const std::vector<std::filesystem::path> &paths, file_visitor_t &visitor)
{
    for (const auto &path : paths)
    {
        std::error_code error;
        if (std::filesystem::is_directory(path, error))
        {
            for (const auto &file : files_in(path))
                if (!is_index(file))
                    scan_file(file, file.string(), visitor);
        }
        else if (is_index(path))
            read_index(path, visitor);
        else
            scan_file(path, path.string(), visitor);
    }
}
