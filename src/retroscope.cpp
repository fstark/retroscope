#include "retroscope.h"
#include "file/file_set.h"
#include "file/disk.h"
#include "file/folder.h"
#include "file/file.h"
#include "file/file_info.h"
#include "file/file_visitor.h"
#include "extract.h"
#include "index.h"
#include "report.h"
#include "scan.h"
#include "rsrc/rsrc.h"
#include "rsrc/rsrc_parser.h"
#include "utils/md5.h"
#include "utils.h"

#include <charconv>
#include <cstdint>
#include <string>
#include <fstream>
#include <format>
#include <iostream>
#include <iomanip>
#include <stdexcept>
#include <cstddef>
#include <vector>
#include <filesystem>
#include <map>
#include <set>
#include <tuple>
#include <unordered_set>
#include <cassert>
#include <algorithm>

std::string string_from_sizes(uint32_t min, uint32_t max)
{
    if (min == max)
        return std::format("{}", min);
    return std::format("{} to {}", min, max);
}
std::string string_from_fork_sizes(uint32_t dmin, uint32_t dmax, uint32_t rmin, uint32_t rmax)
{
    if (dmin + dmax + rmin + rmax == 0)
        return "(empty file)";

    if (rmin + rmax == 0)
        return std::format("(DATA: {} bytes)", string_from_sizes(dmin, dmax));

    if (dmin + dmax == 0)
        return std::format("(RSRC: {} bytes)", string_from_sizes(rmin, rmax));

    return std::format("(DATA: {} bytes, RSRC: {} bytes)",
                       string_from_sizes(dmin, dmax),
                       string_from_sizes(rmin, rmax));
}

std::string string_from_fork_sizes(uint32_t data_size, uint32_t rsrc_size)
{
    return string_from_fork_sizes(data_size, data_size, rsrc_size, rsrc_size);
}

std::string short_sring_from_file(const File &file)
{
    return std::format("{} {}/{}",
                       file.name(), file.type(), file.creator());
}

// Canonical way to describe a file
std::string string_from_file(const File &file)
{
    return std::format("{} {}",
                       short_sring_from_file(file),
                       string_from_fork_sizes(file.data_size(), file.rsrc_size()));
}

std::string string_from_path(const std::vector<std::shared_ptr<Folder>> &path_vector)
{
    if (path_vector.empty())
    {
        return "";
    }

    //  Copy and reverse the path to get root:first
    std::vector<std::shared_ptr<Folder>> reversed_path(path_vector.rbegin(), path_vector.rend());

    std::string result;
    for (size_t i = 0; i < reversed_path.size(); ++i)
    {
        if (i > 0)
        {
            result += ":";
        }
        result += reversed_path[i]->name();
    }
    return result;
}

std::string string_from_disk(const std::shared_ptr<Disk> &disk)
{
    if (!disk)
    {
        return "(no disk)";
    }
    return std::format("{} in {}", disk->name(), disk->path());
}

// Canonical way to describe a group of files
std::string string_from_group(const FileSet::FileGroup &group)
{
    // Sort files by total size (data + resource)
    std::vector<std::shared_ptr<File>> files = group.files;
    // std::sort(files.begin(), files.end(),
    //           [](const std::shared_ptr<File> &a, const std::shared_ptr<File> &b)
    //           {
    //               return (a->data_size() + a->rsrc_size()) < (b->data_size() + b->rsrc_size());
    //           });

    // TODO: to be rewritten with algorithm
    uint32_t min_data_size = 0xffffffff; // should be max
    uint32_t min_rsrc_size = 0xffffffff; // should be max
    uint32_t max_data_size = 0;
    uint32_t max_rsrc_size = 0;

    for (auto &file : files)
    {
        assert(file);
        min_data_size = std::min(min_data_size, file->data_size());
        min_rsrc_size = std::min(min_rsrc_size, file->rsrc_size());
        max_data_size = std::max(max_data_size, file->data_size());
        max_rsrc_size = std::max(max_rsrc_size, file->rsrc_size());
    }

    // END TODO

    return std::format("{} {}/{} {} occurences {}",
                       group.name,
                       group.type,
                       group.creator,
                       group.files.size(),
                       string_from_fork_sizes(min_data_size, max_data_size, min_rsrc_size, max_rsrc_size));
}

class filter_t
{
public:
    virtual ~filter_t() = default;
    virtual bool matches(const File &) = 0;
    virtual bool matches(const Folder &) { return true; }
};

class filter_visitor_t : public file_visitor_t
{
    std::shared_ptr<file_visitor_t> next_;
    std::vector<std::shared_ptr<filter_t>> filters_;

public:
    filter_visitor_t(std::vector<std::shared_ptr<filter_t>> &filters, std::shared_ptr<file_visitor_t> next) : next_(next),
                                                                                                              filters_(filters)
    {
    }

    void visit_file(std::shared_ptr<File> file) override
    {
        for (const auto &filter : filters_)
        {
            if (!filter->matches(*file))
            {
                return;
            }
        }
        // std::cout << std::format(" - .Keeping: {:p} {:p} {} {}\n",
        //                          (void *)this,
        //                          (void *)file.get(),
        //                          string_from_disk(file->disk()),
        //                          string_from_file(*file));

        next_->visit_file(file);
    }

    bool pre_visit_folder(std::shared_ptr<Folder> folder) override
    {
        for (const auto &filter : filters_)
        {
            if (!filter->matches(*folder))
            {
                return false;
            }
        }
        return true;
    }
};

class name_filter_t : public filter_t
{
    std::string pattern_;

public:
    name_filter_t(const std::string &pattern) : pattern_(pattern) {}
    bool matches(const File &file) override
    {
        return has_case_insensitive_substring(file.name(), pattern_);
    }
};

class type_filter_t : public filter_t
{
    std::string type_;

public:
    type_filter_t(const std::string &type) : type_(type) {}
    bool matches(const File &file) override
    {
        return file.type() == type_;
    }
};

class creator_filter_t : public filter_t
{
    std::string creator_;

public:
    creator_filter_t(const std::string &creator) : creator_(creator) {}
    bool matches(const File &file) override
    {
        return file.creator() == creator_;
    }
};

//  Accumulates all files in a list
//  Holds a set of files to exclude
class file_accumulator_t : public file_visitor_t
{
    std::vector<std::shared_ptr<File>> found_files_;
    std::unordered_set<std::string> exclude_keys_;
    bool use_content_comparison_;

public:
    file_accumulator_t(bool use_content_comparison = false) : use_content_comparison_(use_content_comparison) {}
    file_accumulator_t(const std::vector<std::shared_ptr<File>> &exclusion, bool use_content_comparison = false)
        : use_content_comparison_(use_content_comparison)
    {
        for (const auto &file : exclusion)
        {
            exclude_keys_.insert(get_file_key(file));
        }
    }

    void visit_file(std::shared_ptr<File> file) override
    {
        auto key = get_file_key(file);
        bool excluded = is_excluded(file);

        if (!excluded)
        {
            found_files_.push_back(file);
            file->retain_folder();
        }
    }

    const std::vector<std::shared_ptr<File>> &get_found_files() const { return found_files_; }
    void clear() { found_files_.clear(); }

    void switch_exclusion()
    {
        exclude_keys_.clear();
        std::map<std::string, int> key_counts;

        for (const auto &file : found_files_)
        {
            auto key = get_file_key(file);
            exclude_keys_.insert(key);
            key_counts[key]++;
        }

        clear();
    }

    bool is_excluded(const std::shared_ptr<File> &file) const
    {
        auto key = get_file_key(file);
        bool excluded = exclude_keys_.find(key) != exclude_keys_.end();

        return excluded;
    }

private:
    std::string get_file_key(const std::shared_ptr<File> &file) const
    {
        return use_content_comparison_ ? file->content_key() : file->key();
    }
};

//  Collects files and groups them by content/metadata key to find duplicates
class duplicate_detector_t : public file_visitor_t
{
    std::map<std::string, std::vector<std::shared_ptr<File>>> file_groups_;
    size_t empty_file_count_ = 0;
    bool use_content_comparison_;

public:
    duplicate_detector_t(bool use_content_comparison = false) : use_content_comparison_(use_content_comparison) {}

    void visit_file(std::shared_ptr<File> file) override
    {
        //  Empty files are all alike. There can be hundreds, so they are only counted.
        if (use_content_comparison_ && file->data_size() + file->rsrc_size() == 0)
        {
            empty_file_count_++;
            return;
        }
        auto key = get_file_key(file);
        file->retain_folder();
        file_groups_[key].push_back(file);
    }

    void dump_duplicates() const
    {
        size_t duplicate_group_count = 0;
        size_t total_duplicate_files = 0;
        
        // Create a vector of duplicate groups (key, files pairs)
        std::vector<std::pair<std::string, std::vector<std::shared_ptr<File>>>> duplicate_groups;
        
        for (const auto &[key, files] : file_groups_)
        {
            if (files.size() > 1)  // Only include groups with duplicates
            {
                duplicate_groups.emplace_back(key, files);
            }
        }
        
        // Sort the groups by the path of the first file in each group
        std::sort(duplicate_groups.begin(), duplicate_groups.end(),
                 [](const auto& a, const auto& b) {
                     std::string path_a = string_from_path(a.second[0]->retained_path());
                     std::string path_b = string_from_path(b.second[0]->retained_path());
                     
                     // If paths are different, sort by path
                     if (path_a != path_b) {
                         return path_a < path_b;
                     }
                     // If paths are the same, sort by filename
                     return a.second[0]->name() < b.second[0]->name();
                 });
        
        for (const auto &[key, files] : duplicate_groups)
        {
            duplicate_group_count++;
            total_duplicate_files += files.size();
            
            std::cout << std::format("=== Duplicate group {} ({} files) ===\n", 
                                   duplicate_group_count, files.size());
            std::cout << std::format("Key: {}\n", key);
            
            for (const auto &file : files)
            {
                std::string path = string_from_path(file->retained_path());
                std::cout << std::format("  {} in {} ({})\n", 
                                       string_from_file(*file),
                                       string_from_disk(file->disk()),
                                       path.empty() ? "root" : path);
            }
            std::cout << std::endl;
        }
        
        if (duplicate_group_count == 0)
        {
            std::cout << "No duplicate files found.\n";
        }
        else
        {
            std::cout << std::format("Summary: {} duplicate groups with {} total files\n", 
                                   duplicate_group_count, total_duplicate_files);
        }
        if (empty_file_count_ > 1)
            std::cout << std::format("There are also {} empty files, all alike\n", empty_file_count_);
    }

private:
    std::string get_file_key(const std::shared_ptr<File> &file) const
    {
        return use_content_comparison_ ? file->content_key() : file->key();
    }
};

class file_printer_t : public file_visitor_t
{
    void dump_data(const std::vector<uint8_t> &data)
    {
        for (size_t offset = 0; offset < data.size(); offset += 16)
        {
            std::cout << std::format("    {:08x}: ", offset);

            // Hex dump
            for (size_t i = 0; i < 16; ++i)
            {
                if (offset + i < data.size())
                {
                    std::cout << std::format("{:02x} ", data[offset + i]);
                }
                else
                {
                    std::cout << "   ";
                }
            }

            std::cout << " |";

            // ASCII dump
            for (size_t i = 0; i < 16 && offset + i < data.size(); ++i)
            {
                char c = static_cast<char>(data[offset + i]);
                std::cout << (std::isprint(c) ? c : '.');
            }

            std::cout << "|" << std::endl;
        }
    }

public:
    void visit_file(std::shared_ptr<File> file) override
    {
        std::cout << string_from_file(*file) << std::endl;
        std::cout.flush(); // Make sure the file name is printed before any error

        // Show first 16 bytes of data fork in hex + ASCII
        // auto data = file->read_data_all();
        // if (data.size()>0)
        // {
        //     std::cout << "DATA:" << std::endl;
        //     dump_data(data);
        // }
        // auto rsrc = file->read_rsrc_all();
        // if (rsrc.size()>0)
        // {
        //     std::cout << "RSRC:" << std::endl;
        //     dump_data(rsrc);
        // }

        // Dump resource fork if present
        if (file->known_info())
        {
            for (const auto &[type, count] : file->known_info()->resources)
                std::cout << std::format("    {} x {}\n", type, count);
        }
        else if (file->rsrc_size() > 0)
        {
            try
            {
                auto rsrc_data = file->read_rsrc(0, file->rsrc_size());
                if (!rsrc_data.empty())
                {
                    try
                    {
                        // Create a read function lambda for the resource parser
                        auto read_func = [&rsrc_data](uint32_t offset, uint32_t size) -> std::vector<uint8_t>
                        {
                            if (offset >= rsrc_data.size())
                            {
                                return {};
                            }
                            uint32_t available = rsrc_data.size() - offset;
                            uint32_t to_read = std::min(size, available);
                            return std::vector<uint8_t>(rsrc_data.begin() + offset,
                                                        rsrc_data.begin() + offset + to_read);
                        };

                        // Parse and dump the resource fork
                        rsrc_parser_t parser(rsrc_data.size(), read_func);
                        if (parser.is_valid())
                        {
                            parser.dump();

                            // Test the new get_resources API
                            try
                            {
                                auto resources = parser.get_resources();

                                // Show a few examples of the new API
                                for (const auto &resource : resources)
                                {
                                    std::cout << std::format("    {} {} ({} bytes)",
                                                             resource.type(), resource.id(), resource.size());
                                    if (resource.has_name())
                                    {
                                        std::cout << std::format(" \"{}\"", resource.name());
                                    }
                                    std::cout << std::endl;
                                }
                            }
                            catch (const std::exception &e)
                            {
                                std::cout << std::format("    Error reading resources: {}", e.what()) << std::endl;
                            }
                        }
                        else
                        {
                            std::cout << "    Invalid resource fork" << std::endl;
                            // Show first 32 bytes of resource fork in hex for debugging
                        }
                    }
                    catch (const std::exception &e)
                    {
                        std::cout << "    Error parsing resource fork: " << e.what() << std::endl;
                    }
                }
                else
                {
                    std::cout << "    Empty resource fork" << std::endl;
                }
            }
            catch (const std::exception &e)
            {
                std::cerr << "DEBUG: Error reading resource fork for " << file->name() << ": " << e.what() << std::endl;
                std::cout << std::format("    Error reading resource fork: {}", e.what()) << std::endl;
            }
        }
    }
};

//  One line of JSON for each file, for other programs
class json_printer_t : public file_visitor_t
{
public:
    void visit_file(std::shared_ptr<File> file) override
    {
        std::cout << json_from_file(*file) << "\n";
    }
};

//  Which applications there are, in which versions
class application_lister_t : public file_visitor_t
{
    struct build_t
    {
        std::string name;
        file_info_t info;
        uint32_t created;
        uint32_t size;
        std::vector<std::string> places;
    };

    //  Creator, or name for an application without one -> content -> build
    std::map<std::string, std::map<std::string, build_t>> applications_;
    bool show_places_;

public:
    //  Some signatures are a whole address: keep the start, without cutting a character in two
    static std::string shortened(const std::string &text)
    {
        const size_t longest = 60;
        if (text.size() <= longest)
            return text;
        size_t end = longest;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
            end--;
        return text.substr(0, end) + "…";
    }

    static std::string group_of(const File &file)
    {
        const auto &creator = file.creator();
        bool has_creator = creator != "????" && creator.find_first_not_of(" .") != std::string::npos;
        return has_creator ? creator : file.name();
    }

    explicit application_lister_t(bool show_places) : show_places_(show_places) {}

    void visit_file(std::shared_ptr<File> file) override
    {
        auto [it, is_new] = applications_[group_of(*file)].try_emplace(file->content_key());
        auto &build = it->second;
        if (is_new)
            build = {file->name(), read_file_info(*file), file->created(), file->data_size() + file->rsrc_size(), {}};

        std::string path;
        for (const Folder *folder = file->parent(); folder; folder = folder->parent())
            path = folder->name() + ":" + path;
        build.places.push_back(string_from_disk(file->disk()) + " > " + path + file->name());
    }

    void print() const
    {
        size_t build_count = 0;
        for (const auto &[group, builds] : applications_)
        {
            std::vector<const build_t *> sorted;
            for (const auto &[key, build] : builds)
                sorted.push_back(&build);
            //  By day: an index doesn't have the time
            std::stable_sort(sorted.begin(), sorted.end(), [](auto *a, auto *b)
                             { return std::make_pair(a->created / 86400, a->name) < std::make_pair(b->created / 86400, b->name); });

            std::cout << group << "\n";
            for (auto *build : sorted)
            {
                const auto &info = build->info;
                std::string line = std::format("    {} | {} | {} | {} KB", build->name,
                                               info.best_version().empty() ? "no version" : shortened(info.best_version()),
                                               build->created ? string_from_mac_date(build->created) : "no date", (build->size + 1023) / 1024);
                if (info.minimum_kb)
                    line += std::format(" | needs {} KB", info.minimum_kb);
                if (info.has_powerpc_code())
                    line += info.has_68k_code() ? " | 68K and PowerPC" : " | PowerPC only";
                if (build->places.size() > 1)
                    line += std::format(" | {} copies", build->places.size());
                if (!info.error.empty())
                    line += " | " + info.error;
                std::cout << line << "\n";
                if (show_places_)
                    for (const auto &place : build->places)
                        std::cout << "        " << place << "\n";
            }
            build_count += builds.size();
        }
        std::cout << std::format("{} different applications, from {} creators\n", build_count, applications_.size());
    }
};

//  Compares applications with those of an index: are they new?
class newcomer_checker_t : public file_visitor_t
{
    struct known_t
    {
        std::set<std::string> versions;
        std::map<std::string, std::string> places; // content -> where
    };

    std::map<std::string, known_t> applications_;
    std::set<std::string> others_;
    bool is_learning_ = true;
    std::vector<std::string> new_files_;
    size_t known_files_ = 0;

    static std::string version_of(const File &file)
    {
        auto info = read_file_info(file);
        return info.best_version().empty() ? "no version" : application_lister_t::shortened(info.best_version());
    }

public:
    void stop_learning() { is_learning_ = false; }

    void visit_file(std::shared_ptr<File> file) override
    {
        if (file->data_size() + file->rsrc_size() == 0)
            return;
        auto key = file->content_key();
        bool is_application = file->type() == "APPL";
        if (is_learning_)
        {
            if (is_application)
            {
                auto &known = applications_[application_lister_t::group_of(*file)];
                known.versions.insert(version_of(*file));
                known.places.try_emplace(key, file->disk()->path());
            }
            else
                others_.insert(key);
            return;
        }

        if (!is_application)
        {
            if (others_.contains(key))
                known_files_++;
            else
                new_files_.push_back(std::format("{} | {} | {}", file->name(), version_of(*file), file->type()));
            return;
        }
        std::cout << std::format("{} | {} | ", file->name(), version_of(*file));
        auto known = applications_.find(application_lister_t::group_of(*file));
        if (known == applications_.end())
        {
            std::cout << "new application\n";
            return;
        }
        auto &[versions, places] = known->second;
        if (auto place = places.find(key); place != places.end())
        {
            std::cout << "already there, identical, in " << place->second << "\n";
            return;
        }
        std::cout << (versions.contains(version_of(*file)) ? "this version is there, but the file is different" : "new version") << ". There:";
        for (const auto &version : versions)
            std::cout << " [" << version << "]";
        std::cout << "\n";
    }

    void print_others(bool verbose) const
    {
        const size_t shown = verbose ? new_files_.size() : std::min<size_t>(new_files_.size(), 10);
        std::cout << std::format("Other files: {} new, {} already there\n", new_files_.size(), known_files_);
        for (size_t i = 0; i < shown; i++)
            std::cout << "    " << new_files_[i] << "\n";
        if (shown < new_files_.size())
            std::cout << std::format("    and {} more, --verbose lists them\n", new_files_.size() - shown);
    }
};

class icon_extractor_t : public file_visitor_t
{
private:
    struct IconInfo
    {
        std::string source;
        std::vector<uint8_t> data;
    };

    std::map<std::string, std::vector<IconInfo>> unique_icons_; // MD5 -> list of {source, data}

    void process_icon_resource(const rsrc_t &resource, std::shared_ptr<File> file, const std::string &type)
    {
        // Get the icon data
        auto icon_data = resource.data();
        if (!icon_data || icon_data->empty())
        {
            return;
        }

        // Convert to string for MD5 calculation
        std::string data_str(icon_data->begin(), icon_data->end());

        // Calculate MD5 hash
        std::string md5_hash = MD5(data_str).toStr();

        // Create source description
        std::string source = std::format("{}:{} ({} ID {})",
                                         string_from_disk(file->disk()),
                                         string_from_file(*file),
                                         type,
                                         resource.id());

        if (resource.has_name())
        {
            source += std::format(" \"{}\"", resource.name());
        }

        // Add to our collection with icon bitmap data
        unique_icons_[md5_hash].push_back({source, *icon_data});
    }

    void dump_icon_bitmap(const std::vector<uint8_t> &icon_data) const
    {
        // Mac ICON is 32x32 monochrome bitmap, 128 bytes (32*32/8)
        if (icon_data.size() != 128)
        {
            std::cout << "    [Invalid icon size: " << icon_data.size() << " bytes, expected 128]\n";
            return;
        }

        std::cout << "    32x32 bitmap:\n";
        for (int row = 0; row < 32; row++)
        {
            std::cout << "    ";
            for (int col = 0; col < 32; col++)
            {
                // Calculate byte and bit position
                int byte_pos = row * 4 + (col / 8); // 4 bytes per row (32 bits / 8)
                int bit_pos = 7 - (col % 8);        // MSB first

                // Check if bit is set
                bool pixel_set = (icon_data[byte_pos] >> bit_pos) & 1;
                std::cout << (pixel_set ? '#' : ' ');
            }
            std::cout << "\n";
        }
    }

public:
    void visit_file(std::shared_ptr<File> file) override
    {
        // Only process files with resource forks
        if (file->rsrc_size() == 0)
        {
            return;
        }

        auto rsrc_data = file->read_rsrc(0, file->rsrc_size());
        if (rsrc_data.empty())
        {
            return;
        }

        try
        {
            // Set up a lambda for reading from the resource data
            auto read_func = [&rsrc_data](uint32_t offset, uint32_t size) -> std::vector<uint8_t>
            {
                if (offset >= rsrc_data.size())
                {
                    return {};
                }

                uint32_t actual_size = std::min(size, static_cast<uint32_t>(rsrc_data.size() - offset));
                std::vector<uint8_t> result(rsrc_data.begin() + offset, rsrc_data.begin() + offset + actual_size);
                return result;
            };

            rsrc_parser_t parser(rsrc_data.size(), read_func);
            if (!parser.is_valid())
            {
                return;
            }

            // Extract all ICON resources
            parser.iterate_resources("ICON", [this, file](const rsrc_t &resource)
                                     { process_icon_resource(resource, file, "ICON"); });
        }
        catch (const std::exception &e)
        {
            // Silently ignore parsing errors for now
        }
    }

    void dump_icons() const
    {
        std::cout << std::format("Found {} unique ICON resources:\n", unique_icons_.size());

        for (const auto &[md5_hash, icon_infos] : unique_icons_)
        {
            std::cout << std::format("MD5: {} ({} occurrence{})\n",
                                     md5_hash, icon_infos.size(), icon_infos.size() == 1 ? "" : "s");

            // Show sources
            for (const auto &info : icon_infos)
            {
                std::cout << std::format("  - {}\n", info.source);
            }

            // Dump the bitmap (use data from first occurrence)
            if (!icon_infos.empty())
            {
                dump_icon_bitmap(icon_infos[0].data);
            }

            std::cout << std::endl;
        }
    }
};

// class dump_visitor_t : public file_visitor_t
// {
//     size_t indent_ = 0;

// public:
//     void visit_file(std::shared_ptr<File> file) override
//     {
//         std::string indent_str(static_cast<size_t>(indent_ * 2), ' ');
//         std::cout << indent_str << "File: " << file->name()
//                   << " (" << file->type() << "/" << file->creator() << ")"
//                   << " DATA: " << file->data_size() << " bytes"
//                   << " RSRC: " << file->rsrc_size() << " bytes" << std::endl;
//     }

//     bool pre_visit_folder(std::shared_ptr<Folder> folder) override
//     {
//         std::string indent_str(static_cast<size_t>(indent_ * 2), ' ');
//         std::cout << indent_str << "Folder: " << folder->name() << std::endl;
//         indent_++;
//         return true;
//     }

//     void post_visit_folder(std::shared_ptr<Folder>) override
//     {
//         indent_--;
//     }
// };

// Template function to get arguments from flags map with type conversion
template <typename T>
T get_arg(const std::map<std::string, std::string> &flags, const std::string &key, const T &default_value = T{})
{
    auto it = flags.find(key);
    if (it == flags.end())
    {
        return default_value;
    }

    // Generic implementation - should be specialized for specific types
    return default_value;
}

// Specialization for int
template <>
int get_arg<int>(const std::map<std::string, std::string> &flags, const std::string &key, const int &default_value)
{
    auto it = flags.find(key);
    if (it == flags.end())
    {
        return default_value;
    }

    try
    {
        return std::stoi(it->second);
    }
    catch (const std::exception &)
    {
        return default_value;
    }
}

// Specialization for bool
template <>
bool get_arg<bool>(const std::map<std::string, std::string> &flags, const std::string &key, const bool &default_value)
{
    auto it = flags.find(key);
    if (it == flags.end())
    {
        return default_value;
    }

    return it->second == "true";
}

// Specialization for std::string
template <>
std::string get_arg<std::string>(const std::map<std::string, std::string> &flags, const std::string &key, const std::string &default_value)
{
    auto it = flags.find(key);
    if (it == flags.end())
    {
        return default_value;
    }

    return it->second;
}

/*
    All arguments in the for --xxx=yyy or --xxx form are returned in the map 1st argument
    For the rest:
        1st argument is always 'list' or 'diff'
        It is returned as the tuple first argument
        The rest of the arguments are a list of filesystem paths
*/
std::tuple<std::string, std::map<std::string, std::string>, std::vector<std::filesystem::path>> parse_arguments(int argc, char *argv[])
{
    std::map<std::string, std::string> flags;
    std::vector<std::filesystem::path> paths;
    std::string command;

    for (int i = 1; i < argc; ++i)
    {
        std::string arg = argv[i];

        // Check if argument starts with '--'
        if (arg.starts_with("--"))
        {
            std::string key;
            std::string value;

            // Check if it's in the format --xxx=yyy or --xxx=
            size_t equals_pos = arg.find('=');
            if (equals_pos != std::string::npos)
            {
                // Format: --xxx=yyy or --xxx=
                key = arg.substr(2, equals_pos - 2);
                value = arg.substr(equals_pos + 1); // This handles both --xxx=yyy and --xxx=
                flags[key] = value;
            }
            else
            {
                // Format: --xxx (no equals sign)
                key = arg.substr(2);
                flags[key] = "true";
            }
        }
        else
        {
            // Not a flag - first non-flag argument is the command, rest are paths
            if (command.empty())
            {
                command = arg;
            }
            else
            {
                paths.emplace_back(arg);
            }
        }
    }

    return std::make_tuple(command, flags, paths);
}

using namespace std::string_literals;

/*
    retroscope list <file_or_directories> [--type=XXXX] [--creator=XXXX] [--name=substring] [--group]
*/

static const char *usage = R"(Usage: retroscope COMMAND [options] DISK_OR_FOLDER...

Finds the files on old Macintosh disks: HFS and MFS disk images, hard disks, CD-ROMs, DiskCopy images.
Disk images and archives (StuffIt, Compact Pro...) inside a disk are opened too. Archives need the
unar program. A folder is searched with its subfolders. Nothing is ever written to a disk.

Commands:
  apps    The applications, with their versions, dates, sizes and memory
  list    Every file, with its resources
  diff    The files of the last disk that aren't on the others
  dups    The files that are there more than once
  icon    The icons, each one once
  index   Write an index of a folder of disks and archives, or update the one that is there
  check   Say if the applications of a disk or an archive are new: retroscope check INDEX FILE...
  extract Make a small disk with one application and its folder: retroscope extract --name=paint --to=NEW.dsk FILE...

An index can be used in place of the disks, with any command but icon and extract. It has everything about the
files, but not what is in them.

Choose files, with any command:
  --type=XXXX      Only this type. --type=XXXX/YYYY for a type and a creator
  --creator=XXXX   Only this creator
  --name=TEXT      Only names with this text in them

Options:
  --places         apps: show where each application is
  --group          list: put files with the same name, type and creator together
  --json           list: one line of JSON for each file, with its version, dates and MD5
  --content        diff, dups, list --group: compare the content, not only names and sizes
  --to=FILE        index: where to write it. If not given, retroscope.index in the folder
  --path=PATH      extract: the exact file or folder, as "apps --places" shows it: "Disk:Folder:Name"
  --disk-name=NAME extract: the name of the new disk. If not given, that of the folder
  --free=SIZE      extract: leave at least this space on the new disk, such as 800k or 8m
  --alone          extract: only the file, without its folder
  --download       index: also read the disks that are only in the cloud, which downloads them
  --retry          index: read again the disks and archives that had something unreadable
  --remove-missing index: forget the disks that aren't in the folder any more
  --verbose        List everything that couldn't be read, not only a few examples
  --help           Show this text

Examples:
  retroscope apps --places --name=paint ~/Disks
  retroscope index ~/Disks
  retroscope check ~/Disks/retroscope.index ~/Downloads/MacPaint.sit
)";

//  "800k" or "8m", in bytes. 0 if it is anything else: a number without a unit could mean both
static uint64_t parse_size(const std::string &text)
{
    uint32_t number = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    const std::string unit(end, text.data() + text.size());
    if (error != std::errc())
        return 0;
    if (unit == "k" || unit == "K")
        return uint64_t(number) << 10;
    if (unit == "m" || unit == "M")
        return uint64_t(number) << 20;
    return 0;
}

int main(int argc, char *argv[])
{
    if (argc < 2)
    {
        std::cerr << usage;
        return 1;
    }

    try
    {
        // Parse command line arguments
        auto [command, flags, paths] = parse_arguments(argc, argv);

        if (flags.contains("help") || command == "help")
        {
            std::cout << usage;
            return 0;
        }

        //  A mistyped option would otherwise do nothing, without a word
        for (const auto &[flag, value] : flags)
        {
            static const std::set<std::string> known = {"type", "creator", "name", "places", "group", "json", "content", "verbose", "to", "path", "disk-name", "free", "alone", "download", "retry", "remove-missing"};
            if (!known.contains(flag))
            {
                std::cerr << "Error: unknown option --" << flag << ". See retroscope --help\n";
                return 1;
            }
        }

        if (command != "list" && command != "apps" && command != "diff" && command != "icon" && command != "dups" && command != "index" && command != "check" && command != "extract")
        {
            std::cerr << "Error: First argument must be 'list', 'apps', 'diff', 'icon', 'dups', 'index', 'check' or 'extract'\n";
            return 1;
        }

        // Check if we have any paths to process
        if (paths.empty())
        {
            std::cerr << "Error: No paths specified for processing\n";
            return 1;
        }

        gType = get_arg(flags, "type", ""s);
        gCreator = get_arg(flags, "creator", ""s);
        gName = get_arg(flags, "name", ""s);
        gGroup = get_arg(flags, "group", false);
        gContent = get_arg(flags, "content", false);

        //  If gType is in the form of "XXXX/XXXX" split into type and creator
        size_t slash_pos = gType.find('/');
        if (slash_pos != std::string::npos)
        {
            gCreator = gType.substr(slash_pos + 1);
            gType = gType.substr(0, slash_pos);
        }

        std::vector<std::shared_ptr<filter_t>> filters;
        if (!gName.empty())
        {
            filters.push_back(std::make_shared<name_filter_t>(gName));
        }
        if (!gType.empty())
        {
            filters.push_back(std::make_shared<type_filter_t>(gType));
        }
        if (!gCreator.empty())
        {
            filters.push_back(std::make_shared<creator_filter_t>(gCreator));
        }

        //  Whatever the command, say at the end what couldn't be read
        struct report_at_end_t
        {
            bool verbose;
            ~report_at_end_t()
            {
                std::cout.flush();
                print_not_read(verbose);
            }
        } report_at_end{get_arg(flags, "verbose", false)};

        if (command == "index")
        {
            if (paths.size() != 1)
            {
                std::cerr << "Error: 'index' needs one folder\n";
                return 1;
            }
            auto to = get_arg(flags, "to", ""s);
            update_index(paths[0], to.empty() ? paths[0] / "retroscope.index" : std::filesystem::path(to),
                         {get_arg(flags, "download", false), get_arg(flags, "retry", false), get_arg(flags, "remove-missing", false)});
            return 0;
        }

        if (command == "check")
        {
            if (paths.size() < 2 || !is_index(paths[0]))
            {
                std::cerr << "Error: 'check' needs an index, then the files to compare with it\n";
                return 1;
            }
            auto checker = std::make_shared<newcomer_checker_t>();
            filter_visitor_t visitor{filters, checker};
            size_t unread_count = 0;
            listen_to_not_read([&unread_count](const std::string &, const std::string &) { unread_count++; });
            read_index(paths[0], *checker);
            listen_to_not_read(nullptr);
            checker->stop_learning();
            scan_paths({paths.begin() + 1, paths.end()}, visitor);
            checker->print_others(get_arg(flags, "verbose", false));
            if (unread_count)
                std::cout << std::format("The index has {} disks and archives that couldn't be read: something \"new\" could be in one of them\n", unread_count);
            return 0;
        }

        if ((command == "icon" || command == "extract") && std::any_of(paths.begin(), paths.end(), [](const auto &path) { return is_index(path); }))
        {
            std::cerr << "Error: an index doesn't have what is in the files: use the disk itself\n";
            return 1;
        }

        if (command == "extract")
        {
            auto to = get_arg(flags, "to", ""s), path = get_arg(flags, "path", ""s);
            if (to.empty() || (path.empty() && filters.empty()))
            {
                std::cerr << "Error: 'extract' needs --to=FILE, and --name, --creator or --path to say what to take\n";
                return 1;
            }
            const uint64_t free_bytes = flags.contains("free") ? parse_size(get_arg(flags, "free", ""s)) : 0;
            if (flags.contains("free") && (free_bytes == 0 || free_bytes > uint64_t(1000) << 20))
            {
                std::cerr << "Error: --free needs a size with its unit, such as 800k or 8m, and 1000m at most\n";
                return 1;
            }
            if (path.empty() && gType.empty())
                filters.push_back(std::make_shared<type_filter_t>("APPL"));
            auto extractor = std::make_shared<extractor_t>(path, get_arg(flags, "alone", false));
            filter_visitor_t visitor{filters, extractor};
            //  What is unreadable elsewhere on a large disk isn't the question here
            std::vector<std::pair<std::string, std::string>> unread;
            listen_to_not_read([&unread](const std::string &where, const std::string &why) { unread.emplace_back(where, why); });
            scan_paths(paths, visitor);
            listen_to_not_read(nullptr);
            for (const auto &[where, why] : unread)
                if (extractor->is_concerned_by(where))
                    not_read(where, why);
            extractor->write(to, get_arg(flags, "disk-name", ""s), free_bytes);
            return 0;
        }

        if (command == "apps")
        {
            if (gType.empty())
                filters.push_back(std::make_shared<type_filter_t>("APPL"));
            auto lister = std::make_shared<application_lister_t>(get_arg(flags, "places", false));
            filter_visitor_t visitor{filters, lister};
            scan_paths(paths, visitor);
            lister->print();
            return 0;
        }

        if (command == "list" && get_arg(flags, "json", false))
        {
            filter_visitor_t visitor{filters, std::make_shared<json_printer_t>()};
            scan_paths(paths, visitor);
            return 0;
        }

        if (command == "icon")
        {
            auto icon_extractor = std::make_shared<icon_extractor_t>();
            filter_visitor_t visitor{filters, icon_extractor};
            scan_paths(paths, visitor);
            icon_extractor->dump_icons();
            return 0;
        }

        if (command == "dups")
        {
            auto duplicate_detector = std::make_shared<duplicate_detector_t>(gContent);
            filter_visitor_t visitor{filters, duplicate_detector};
            scan_paths(paths, visitor);
            duplicate_detector->dump_duplicates();
            return 0;
        }

        if (command == "list" && !gGroup)
        {
            auto printer = std::make_shared<file_printer_t>();
            filter_visitor_t visitor{filters, printer};
            scan_paths(paths, visitor);
            return 0;
        }

        //  We will need to keep the files somewhere
        auto accumulator = std::make_shared<file_accumulator_t>(gContent);
        filter_visitor_t visitor{filters, accumulator};

        if (command == "list")
        {
            scan_paths(paths, visitor);
        }
        else
        {
            //  We pick out the last path
            if (paths.size() < 2)
            {
                std::cerr << "Error: 'diff' command requires at least two paths\n";
                return 1;
            }
            auto last_path = paths.back();
            paths.pop_back();
            scan_paths(paths, visitor);
            accumulator->switch_exclusion();
            scan_paths({last_path}, visitor);
        }

        if (!gGroup)
        {
            // we print the files [should be done with a printer visitor]
            // Create a copy of the files and sort them alphabetically
            auto files = accumulator->get_found_files();
            std::sort(files.begin(), files.end(), [](const std::shared_ptr<File> &a, const std::shared_ptr<File> &b)
                      { return string_from_file(*a) < string_from_file(*b); });

            for (auto &file : files)
            {
                std::cout << string_from_file(*file) << std::endl;
            }

            return 0;
        }

        //  We process the grouping command
        FileSet file_set(gContent);
        for (auto &file : accumulator->get_found_files())
        {
            file_set.add_file(file);
        }
        std::cout << "Found " << file_set.group_count() << " groups with a total of " << file_set.file_count() << " files.\n";
        for (const auto &[key, group] : file_set.get_groups())
        {
            std::cout << string_from_group(*group) << std::endl;
            for (auto &file : group->files)
            {
                std::cout << "    Disk: " << string_from_disk(file->disk()) << std::endl;
                std::cout << "          Path: " << string_from_path(file->retained_path()) << std::endl;
            }
        }
    }
    catch (const std::filesystem::filesystem_error &e)
    {
        std::cerr << "Filesystem Error: " << e.what() << "\n";
        std::cerr << "Path: " << e.path1() << "\n";
        return 1;
    }
    catch (const std::out_of_range &e)
    {
        std::cerr << "Range Error: " << e.what() << "\n";
        return 1;
    }
    catch (const std::runtime_error &e)
    {
        std::cerr << "Runtime Error: " << e.what() << "\n";
        return 1;
    }
    catch (const std::invalid_argument &e)
    {
        std::cerr << "Invalid Argument: " << e.what() << "\n";
        return 1;
    }
    catch (const std::exception &e)
    {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }

    return 0;
}
