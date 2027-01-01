#include "split_archive.h"

#include "data/memory_datasource.h"
#include "report.h"
#include "utils.h"

#include <algorithm>
#include <format>

//  The header: 41A7, the number of the part, the name of the archive in 64 bytes, its type, creator and flags, two dates,
//  the sizes of its resource and data forks, and a checksum of this part. Then comes a piece of the two forks, in this order.
static const size_t header_size = 100, number_at = 2, name_at = 4, resources_at = 0x56, data_at = 0x5A, checksum_at = 0x5E;
static const size_t max_name = 63;

static std::string header_of(datasource_t &part)
{
    auto block = part.read_block(0, header_size);
    return {static_cast<const char *>(block.data()), header_size};
}

static uint32_t number(const std::string &header, size_t at) { return be32(reinterpret_cast<const uint8_t *>(header.data()) + at); }

bool is_archive_part(datasource_t &source)
{
    if (source.size() <= header_size)
        return false;
    auto header = header_of(source);
    size_t length = static_cast<uint8_t>(header[name_at]);
    return header.starts_with("\x41\xA7") && length > 0 && length <= max_name;
}

std::string split_archive_name(datasource_t &part)
{
    auto header = header_of(part);
    return from_macroman(header.substr(name_at + 1, static_cast<uint8_t>(header[name_at])));
}

std::shared_ptr<datasource_t> split_archives_t::add(const std::shared_ptr<datasource_t> &part)
{
    auto header = header_of(*part);
    auto &[parts, complete] = archives_[header.substr(name_at, checksum_at - name_at)];
    if (complete || !parts.emplace(be16(reinterpret_cast<const uint8_t *>(header.data()) + number_at), part).second)
        return nullptr;

    uint64_t resources = number(header, resources_at), expected = resources + number(header, data_at), size = 0;
    for (const auto &[_, source] : parts)
        size += source->size() - header_size;
    if (size != expected || parts.begin()->first != 1 || parts.rbegin()->first != static_cast<int>(parts.size()))
        return nullptr;

    std::vector<uint8_t> bytes;
    bytes.reserve(size);
    for (const auto &[_, source] : parts)
    {
        auto block = source->read_block(header_size, source->size() - header_size);
        auto start = static_cast<const uint8_t *>(block.data());
        bytes.insert(bytes.end(), start, start + block.size());
    }
    bytes.erase(bytes.begin(), bytes.begin() + resources);
    auto where = parts.begin()->second->description();
    parts.clear();
    complete = true;
    return std::make_shared<memory_datasource_t>(std::move(bytes), where);
}

void split_archives_t::report_missing() const
{
    for (const auto &[_, archive] : archives_)
        for (const auto &[number, part] : archive.parts)
            not_read(part->description(), std::format("part {} of a split archive, whose other parts aren't all in the same file", number));
}
