#include "data/ndif_datasource.h"

#include "data/memory_datasource.h"
#include "file/file.h"
#include "rsrc/rsrc.h"
#include "rsrc/rsrc_parser.h"
#include "utils.h"

#include <format>

//  Apple Data Compression: runs of bytes, and copies of what was written before
static void decompress_adc(const uint8_t *in, const uint8_t *end, uint8_t *out, uint8_t *out_end)
{
    uint8_t *start = out;
    while (in < end && out < out_end)
    {
        uint8_t code = *in++;
        size_t length, distance = 0;
        if (code & 0x80)
            length = (code & 0x7F) + 1;
        else if (code & 0x40)
        {
            if (end - in < 2)
                break;
            length = (code & 0x3F) + 4;
            distance = be16(in) + 1;
            in += 2;
        }
        else
        {
            if (end - in < 1)
                break;
            length = (code >> 2) + 3;
            distance = (((code & 3) << 8) | *in++) + 1;
        }

        length = std::min<size_t>(length, out_end - out);
        if (distance == 0)
        {
            if (static_cast<size_t>(end - in) < length)
                break;
            out = std::copy(in, in + length, out);
            in += length;
        }
        else
        {
            if (distance > static_cast<size_t>(out - start))
                throw std::runtime_error("damaged compressed disk image");
            for (; length; length--, out++)
                *out = out[-static_cast<ptrdiff_t>(distance)];
        }
    }
    if (out != out_end)
        throw std::runtime_error("damaged compressed disk image");
}

std::shared_ptr<datasource_t> open_ndif_image(const File &file, const std::string &description)
{
    if (file.rsrc_size() == 0)
        return nullptr;

    auto fork = file.read_rsrc_all();
    auto read = [&fork](uint32_t offset, uint32_t size) -> std::vector<uint8_t>
    {
        if (offset >= fork.size())
            return {};
        size = std::min<uint32_t>(size, fork.size() - offset);
        return {fork.begin() + offset, fork.begin() + offset + size};
    };
    rsrc_parser_t parser(fork.size(), read);
    if (!parser.is_valid())
        return nullptr;

    std::shared_ptr<std::vector<uint8_t>> map;
    parser.iterate_resources("bcem", [&map](const rsrc_t &resource)
                             { if (!map) map = resource.data(); });
    const size_t header_size = 128, entry_size = 12;
    if (!map || map->size() < header_size)
        return nullptr;

    //  The entries are in order. Each has the first sector, a kind, and where the bytes are.
    //  The last one only marks the end.
    enum : uint8_t { ZERO = 0x00, RAW = 0x02, KENCODE = 0x80, ADC = 0x83, END = 0xFF };
    const uint64_t sector = 512;
    uint32_t sectors = be32(map->data() + 68);
    uint32_t data_start = be32(map->data() + 76);
    uint32_t count = be32(map->data() + 124);
    if (map->size() < header_size + uint64_t(count) * entry_size || sectors > 0x400000)
        throw std::runtime_error("damaged disk image: its map is too short");

    auto data = file.read_data_all();
    std::vector<uint8_t> disk(sectors * sector);
    for (uint32_t i = 0; i + 1 < count; i++)
    {
        const uint8_t *entry = map->data() + header_size + i * entry_size;
        uint64_t start = (be32(entry) >> 8) * sector, end = (be32(entry + entry_size) >> 8) * sector;
        uint8_t kind = entry[3];
        uint64_t offset = uint64_t(data_start) + be32(entry + 4), length = be32(entry + 8);
        if (kind == END)
            break;
        if (end < start || end > disk.size() || (kind != ZERO && offset + length > data.size()))
            throw std::runtime_error("damaged disk image: its map is wrong, or a part is in another file");

        if (kind == RAW)
            std::copy_n(data.begin() + offset, std::min(length, end - start), disk.begin() + start);
        else if (kind == ADC)
            decompress_adc(data.data() + offset, data.data() + offset + length, disk.data() + start, disk.data() + end);
        else if (kind != ZERO)
            throw std::runtime_error(std::format("disk image compressed with method 0x{:02x}{}", kind, kind == KENCODE ? " (KenCode)" : ""));
    }
    return std::make_shared<memory_datasource_t>(std::move(disk), description);
}
