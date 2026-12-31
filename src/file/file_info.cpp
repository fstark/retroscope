#include "file/file_info.h"

#include "file/disk.h"
#include "file/file.h"
#include "file/folder.h"
#include "rsrc/rsrc.h"
#include "rsrc/rsrc_parser.h"
#include "utils.h"
#include "utils/md5.h"

#include <chrono>
#include <format>

//  A Pascal string in a resource, without the spaces and line ends around it
static std::string text_at(const std::vector<uint8_t> &data, size_t at)
{
    if (at >= data.size())
        return "";
    size_t length = std::min<size_t>(data[at], data.size() - at - 1);
    std::string text(data.begin() + at + 1, data.begin() + at + 1 + length);
    for (char &c : text)
        if (static_cast<unsigned char>(c) < 32)
            c = ' ';
    auto first = text.find_first_not_of(' ');
    if (first == std::string::npos)
        return "";
    return from_macroman(text.substr(first, text.find_last_not_of(' ') - first + 1));
}

//  A signature is a Pascal string, but some programmers wrote plain text: its first letter is then
//  not the length of what follows
static std::string signature_text(const std::vector<uint8_t> &data)
{
    if (data.size() > 1 && data.size() < 256 && data[0] >= 32 && data[0] + 1u != data.size() && data[0] + 2u != data.size())
    {
        std::vector<uint8_t> counted = {static_cast<uint8_t>(data.size())};
        counted.insert(counted.end(), data.begin(), data.end());
        return text_at(counted, 0);
    }
    return text_at(data, 0);
}

//  The numbers at the start of a 'vers' resource, for those without a text
static std::string version_from_numbers(const std::vector<uint8_t> &data)
{
    if (data.size() < 4 || (data[0] == 0 && data[1] == 0))
        return "";
    std::string text = std::format("{:x}.{:x}", data[0], data[1] >> 4);
    if (data[1] & 15)
        text += std::format(".{:x}", data[1] & 15);
    if (data[2] == 0x20 || data[2] == 0x40 || data[2] == 0x60)
        text += std::format("{}{}", data[2] == 0x20 ? 'd' : data[2] == 0x40 ? 'a' : 'b', data[3]);
    return text;
}

static void read_resources(const File &file, const std::vector<uint8_t> &fork, file_info_t &info)
{
    auto read = [&fork](uint32_t offset, uint32_t size) -> std::vector<uint8_t>
    {
        if (offset >= fork.size())
            return {};
        size = std::min<uint32_t>(size, fork.size() - offset);
        return {fork.begin() + offset, fork.begin() + offset + size};
    };
    rsrc_parser_t parser(fork.size(), read);
    if (!parser.is_valid())
    {
        info.error = "invalid resource fork";
        return;
    }

    std::map<int, std::string> versions, long_versions, signatures;
    std::map<int, std::vector<uint8_t>> sizes;
    for (const auto &resource : parser.get_resources())
    {
        info.resources[resource.type()]++;
        const auto &data = *resource.data();
        if (resource.type() == "vers" && data.size() >= 7)
        {
            auto text = text_at(data, 6);
            versions[resource.id()] = text.empty() ? version_from_numbers(data) : text;
            long_versions[resource.id()] = text_at(data, 7 + data[6]);
        }
        else if (resource.type() == "SIZE" && data.size() >= 10)
            sizes[resource.id()] = data;
        else if (resource.type() == file.creator())
            signatures[resource.id()] = signature_text(data);
    }

    for (const auto &[id, text] : versions)
        if (info.version.empty())
        {
            info.version = text;
            info.version_long = long_versions[id];
        }
    if (signatures.contains(0) || signatures.size() == 1)
        info.signature = signatures.contains(0) ? signatures[0] : signatures.begin()->second;

    //  -1 is the author's choice, 0 and 1 are what the user asked for in the Finder
    for (int id : {-1, 0, 1})
        if (sizes.contains(id) && info.minimum_kb == 0)
        {
            info.preferred_kb = be32(sizes[id].data() + 2) / 1024;
            info.minimum_kb = be32(sizes[id].data() + 6) / 1024;
        }
}

file_info_t read_file_info(const File &file)
{
    if (file.known_info())
        return *file.known_info();

    file_info_t info;
    try
    {
        auto data = file.read_data_all();
        auto rsrc = file.read_rsrc_all();
        if (data.size() != file.data_size() || rsrc.size() != file.rsrc_size())
            info.error = "the disk ends before the file";
        for (size_t i = 0; i < std::min<size_t>(16, data.size()); i++)
            info.data_start += std::format("{:02x}", data[i]);
        if (!data.empty())
            info.data_md5 = MD5(std::string(data.begin(), data.end())).toStr();
        if (!rsrc.empty())
        {
            info.rsrc_md5 = MD5(std::string(rsrc.begin(), rsrc.end())).toStr();
            read_resources(file, rsrc, info);
        }
    }
    catch (const std::exception &e)
    {
        info.error = e.what();
    }
    return info;
}

std::string string_from_mac_date(uint32_t date)
{
    if (date == 0)
        return "";
    using namespace std::chrono;
    auto day = sys_days{1904y / January / 1} + days{date / 86400};
    return std::format("{:%Y-%m-%d}", day);
}

uint32_t mac_date_from_string(const std::string &date)
{
    int year;
    unsigned month, day;
    if (sscanf(date.c_str(), "%d-%u-%u", &year, &month, &day) != 3)
        return 0;
    using namespace std::chrono;
    auto days_since_1904 = sys_days{std::chrono::year{year} / std::chrono::month{month} / std::chrono::day{day}} - sys_days{1904y / January / 1};
    //  Not 0 for the first day, as this means that there is no date
    return std::max<uint32_t>(1, static_cast<uint32_t>(days_since_1904.count() * 86400));
}

std::string json_quoted(const std::string &text)
{
    std::string result = "\"";
    for (char c : text)
    {
        if (c == '"' || c == '\\')
            result += '\\';
        if (static_cast<unsigned char>(c) < 32 || c == 127)
            result += std::format("\\u{:04x}", static_cast<unsigned char>(c));
        else
            result += c;
    }
    return result + "\"";
}

std::string json_from_file(const File &file, bool for_index)
{
    auto info = read_file_info(file);

    std::string path;
    for (const Folder *folder = file.parent(); folder; folder = folder->parent())
        path = folder->raw_name() + (path.empty() ? "" : ":") + path;

    std::string json = std::format(R"({{"image":{},"path":{},"name":{},"type":{},"creator":{},"data":{},"rsrc":{},"created":{},"modified":{})",
                                   json_quoted(file.disk()->path()), json_quoted(path), json_quoted(file.raw_name()), json_quoted(file.type()), json_quoted(file.creator()),
                                   file.data_size(), file.rsrc_size(), json_quoted(string_from_mac_date(file.created())), json_quoted(string_from_mac_date(file.modified())));
    auto add = [&json](const char *key, const std::string &value)
    {
        if (!value.empty())
            json += std::format(",\"{}\":{}", key, json_quoted(value));
    };
    add("version", info.version);
    add("version_long", info.version_long);
    add("signature", info.signature);
    if (info.minimum_kb)
        json += std::format(",\"minimum_kb\":{},\"preferred_kb\":{}", info.minimum_kb, info.preferred_kb);
    add("data_start", info.data_start);
    add("data_md5", info.data_md5);
    add("rsrc_md5", info.rsrc_md5);
    //  Often the same as rsrc_md5's, but not when the resources are in another order
    if (for_index && file.rsrc_size())
        add("content", file.resources_md5());
    add("error", info.error);
    if (!info.resources.empty())
    {
        json += ",\"resources\":{";
        bool first = true;
        for (const auto &[type, count] : info.resources)
        {
            json += std::format("{}{}:{}", first ? "" : ",", json_quoted(type), count);
            first = false;
        }
        json += "}";
    }
    return json + "}";
}
