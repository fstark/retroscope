#include "index.h"

#include "archive.h"
#include "file/disk.h"
#include "file/file.h"
#include "file/file_info.h"
#include "file/folder.h"
#include "fork.h"
#include "report.h"
#include "scan.h"
#include "utils.h"

#include <algorithm>
#include <chrono>
#include <charconv>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <sys/stat.h>

namespace fs = std::filesystem;

static const std::string first_line = R"({"retroscope_index":1})";
static const std::string source_mark = R"({"source":)", not_read_mark = R"({"not_read":)", first_mark = R"({"retroscope_index":)";

// ---- Just enough JSON to read our own lines: strings, numbers, and one level of objects

class json_reader_t
{
    const std::string &text_;
    size_t at_ = 0;

    [[noreturn]] void fail() const { throw std::runtime_error(std::format("the index is damaged, at: {}", text_.substr(0, 80))); }
    char next()
    {
        if (at_ >= text_.size())
            fail();
        return text_[at_++];
    }
    void expect(char c)
    {
        if (next() != c)
            fail();
    }
    std::string string()
    {
        std::string result;
        expect('"');
        for (char c = next(); c != '"'; c = next())
        {
            if (c != '\\')
            {
                result += c;
                continue;
            }
            c = next();
            if (c == 'u') // only written for control characters
            {
                unsigned code = 0;
                if (at_ + 4 > text_.size() || std::from_chars(text_.data() + at_, text_.data() + at_ + 4, code, 16).ec != std::errc() || code > 127)
                    fail();
                at_ += 4;
                c = static_cast<char>(code);
            }
            result += c;
        }
        return result;
    }
    int64_t number()
    {
        int64_t value = 0;
        auto [end, error] = std::from_chars(text_.data() + at_, text_.data() + text_.size(), value);
        if (error != std::errc())
            fail();
        at_ = end - text_.data();
        return value;
    }

public:
    std::map<std::string, std::string> strings;
    std::map<std::string, int64_t> numbers;
    std::map<std::string, std::map<std::string, int>> objects;

    explicit json_reader_t(const std::string &text) : text_(text)
    {
        expect('{');
        char separator = ',';
        while (separator == ',')
        {
            auto key = string();
            expect(':');
            if (at_ >= text_.size())
                fail();
            if (text_[at_] == '"')
                strings[key] = string();
            else if (text_[at_] == '{')
            {
                auto &object = objects[key];
                do
                {
                    at_++;
                    auto name = string();
                    expect(':');
                    object[name] = static_cast<int>(number());
                } while (at_ < text_.size() && text_[at_] == ',');
                expect('}');
            }
            else
                numbers[key] = number();
            separator = next();
        }
        if (separator != '}')
            fail();
    }

    std::string text(const char *key) const
    {
        auto it = strings.find(key);
        return it == strings.end() ? "" : it->second;
    }
    uint32_t value(const char *key) const
    {
        auto it = numbers.find(key);
        return it == numbers.end() ? 0 : static_cast<uint32_t>(it->second);
    }
};

// ---- Reading

//  The size of a fork is known, but not what is in it
class unavailable_fork_t : public fork_t
{
    uint32_t size_;

public:
    explicit unavailable_fork_t(uint32_t size) : size_(size) {}
    uint32_t size() const override { return size_; }
    std::vector<uint8_t> read(uint32_t, uint32_t) override { throw std::runtime_error("the content isn't in the index"); }
};

bool is_index(const fs::path &path)
{
    std::ifstream file(path, std::ios::binary);
    std::string start(first_mark.size(), '\0');
    file.read(start.data(), start.size());
    return file && start == first_mark;
}

static std::ifstream open_index(const fs::path &path)
{
    std::ifstream file(path, std::ios::binary);
    std::string line;
    if (!file || !std::getline(file, line))
        throw std::runtime_error("cannot read the index " + path.string());
    if (line != first_line)
        throw std::runtime_error(path.string() + " was made by another version of retroscope. Delete it, and make it again");
    return file;
}

void read_index(const fs::path &path, file_visitor_t &visitor)
{
    auto file = open_index(path);
    std::map<std::string, std::shared_ptr<Folder>> folders; // of the current disk, by path
    std::shared_ptr<Disk> disk;

    auto folder_at = [&folders](auto &self, const std::string &folder_path) -> std::shared_ptr<Folder>
    {
        auto &folder = folders[folder_path];
        if (!folder)
        {
            auto colon = folder_path.rfind(':');
            folder = std::make_shared<Folder>(colon == std::string::npos ? folder_path : folder_path.substr(colon + 1));
            if (colon != std::string::npos)
                self(self, folder_path.substr(0, colon))->add_folder(folder);
        }
        return folder;
    };

    std::string line;
    while (std::getline(file, line))
    {
        if (line.starts_with(source_mark))
            continue;
        json_reader_t record(line);
        if (line.starts_with(not_read_mark))
        {
            not_read(record.text("not_read"), record.text("why"));
            continue;
        }

        auto image = record.text("image"), folder_path = record.text("path");
        if (!disk || disk->path() != image)
        {
            disk = std::make_shared<Disk>(folder_path.substr(0, folder_path.find(':')), image);
            folders.clear();
        }
        auto fork = [](uint32_t size) -> std::unique_ptr<fork_t>
        { return size ? std::make_unique<unavailable_fork_t>(size) : nullptr; };
        auto entry = std::make_shared<File>(disk, record.text("name"), record.text("type"), record.text("creator"),
                                            fork(record.value("data")), fork(record.value("rsrc")));
        entry->set_dates(mac_date_from_string(record.text("created")), mac_date_from_string(record.text("modified")));

        auto info = std::make_shared<file_info_t>();
        info->version = record.text("version");
        info->version_long = record.text("version_long");
        info->signature = record.text("signature");
        info->minimum_kb = record.value("minimum_kb");
        info->preferred_kb = record.value("preferred_kb");
        info->data_start = record.text("data_start");
        info->data_md5 = record.text("data_md5");
        info->rsrc_md5 = record.text("rsrc_md5");
        info->error = record.text("error");
        info->resources = record.objects["resources"];
        entry->set_known(info, record.text("content"));

        folder_at(folder_at, folder_path)->add_file(entry);
        visitor.visit_file(entry);
    }
}

// ---- Making

struct indexed_source_t
{
    int64_t size = 0, modified = 0;
    std::vector<std::string> lines; ///< its files, and what couldn't be read
};

//  By path in the folder
using index_t = std::map<std::string, indexed_source_t>;

static index_t load(const fs::path &path)
{
    index_t index;
    auto file = open_index(path);
    indexed_source_t *current = nullptr;
    std::string line;
    while (std::getline(file, line))
    {
        if (line.starts_with(source_mark))
        {
            json_reader_t record(line);
            current = &index[record.text("source")];
            current->size = record.numbers["size"];
            current->modified = record.numbers["modified"];
        }
        else if (current)
            current->lines.push_back(line);
    }
    return index;
}

//  The old index stays until the new one is complete
static void save(const index_t &index, const fs::path &path)
{
    auto temporary = path;
    temporary += ".new";
    {
        std::ofstream file(temporary, std::ios::binary);
        file << first_line << "\n";
        for (const auto &[name, source] : index)
        {
            file << std::format("{{\"source\":{},\"size\":{},\"modified\":{}}}\n", json_quoted(name), source.size, source.modified);
            for (const auto &line : source.lines)
                file << line << "\n";
        }
        file.close();
        if (!file)
            throw std::runtime_error("cannot write " + temporary.string());
    }
    fs::rename(temporary, path);
}

//  Keeps the line of each file
class index_visitor_t : public file_visitor_t
{
    std::vector<std::string> &lines_;

public:
    explicit index_visitor_t(std::vector<std::string> &lines) : lines_(lines) {}
    void visit_file(std::shared_ptr<File> file) override { lines_.push_back(json_from_file(*file, true)); }
};

//  A file that Dropbox or iCloud shows, but that isn't on this computer: reading it would download it
static bool is_only_in_the_cloud([[maybe_unused]] const struct stat &status)
{
#ifdef SF_DATALESS
    return status.st_flags & SF_DATALESS;
#else
    return false;
#endif
}

//  A disk that didn't change can still have more to say
static bool deserves_another_try(const indexed_source_t &source, bool retry)
{
    return std::any_of(source.lines.begin(), source.lines.end(), [retry](const std::string &line)
                       { return line.starts_with(not_read_mark) && (retry || (line.contains("needs the unar program") && can_open_archives())); });
}

void update_index(const fs::path &folder, const fs::path &index_path, const index_options_t &options)
{
    if (!fs::is_directory(folder))
        throw std::runtime_error(folder.string() + " is not a folder");

    index_t index;
    if (fs::exists(index_path))
        index = load(index_path);

    std::map<std::string, bool> is_there;
    size_t read_count = 0, same_count = 0;
    auto last_save = std::chrono::steady_clock::now();
    for (const auto &path : files_in(folder))
    {
        if (path.filename().string().starts_with(".") || is_index(path))
            continue;
        auto name = path.lexically_relative(folder).generic_string();
        is_there[name] = true;

        struct stat status;
        if (stat(path.c_str(), &status) != 0)
        {
            not_read(name, "cannot be opened");
            continue;
        }
        auto known = index.find(name);
        if (known != index.end() && known->second.size == status.st_size && known->second.modified == status.st_mtime &&
            !deserves_another_try(known->second, options.retry))
        {
            same_count++;
            continue;
        }
        if (is_only_in_the_cloud(status) && !options.download)
        {
            not_read(name, "only in the cloud. --download reads it");
            continue;
        }

        indexed_source_t source{status.st_size, status.st_mtime, {}};
        index_visitor_t visitor(source.lines);
        listen_to_not_read([&source](const std::string &where, const std::string &why)
                           { source.lines.push_back(std::format("{{\"not_read\":{},\"why\":{}}}", json_quoted(where), json_quoted(why))); });
        scan_file(path, name, visitor);
        listen_to_not_read(nullptr);
        std::cout << std::format("{}: {} entries", name, source.lines.size()) << std::endl;
        index[name] = std::move(source);
        read_count++;

        //  A large folder can take long: don't lose everything if it is interrupted
        if (std::chrono::steady_clock::now() - last_save > std::chrono::minutes(1))
        {
            save(index, index_path);
            last_save = std::chrono::steady_clock::now();
        }
    }

    size_t missing_count = 0;
    for (auto it = index.begin(); it != index.end();)
    {
        bool is_missing = !is_there.contains(it->first);
        missing_count += is_missing;
        it = is_missing && options.remove_missing ? index.erase(it) : std::next(it);
    }
    save(index, index_path);

    std::cout << std::format("{}: {} disks and archives, {} read now, {} as before\n", index_path.string(), index.size(), read_count, same_count);
    if (missing_count)
        std::cout << std::format("{} aren't in the folder: {}\n", missing_count,
                                 options.remove_missing ? "forgotten" : "kept in the index, --remove-missing forgets them");
}
