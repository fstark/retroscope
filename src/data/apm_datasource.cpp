#include "data/apm_datasource.h"
#include "data/range_datasource.h"
#include "utils.h"
#include <algorithm>
#include <cstring>

//  The size of the blocks that the map counts in, or 0 if there is no map.
//  Hard disks use 512 bytes, some CD-ROMs 2048.
static uint32_t map_block_size(datasource_t &source)
{
    for (uint32_t size : {512u, 2048u})
    {
        if (source.size() < 2ull * size)
            continue;
        block_t entry = source.read_block(size, 512);
        if (be16(static_cast<const uint8_t *>(entry.data())) == 0x504D)
            return size;
    }
    return 0;
}

std::vector<std::shared_ptr<datasource_t>> make_apm_datasource(std::shared_ptr<datasource_t> source)
{
    std::vector<std::shared_ptr<datasource_t>> partitions;

    uint64_t block_size = map_block_size(*source);
    if (block_size == 0)
        return partitions;

    block_t first = source->read_block(block_size, 512);
    uint32_t map_blocks = be32(static_cast<const uint8_t *>(first.data()) + 4); // pmMapBlkCnt

    for (uint64_t i = 1; i <= map_blocks && (i + 1) * block_size <= source->size(); i++)
    {
        block_t block = source->read_block(i * block_size, 512);
        const uint8_t *entry = static_cast<const uint8_t *>(block.data());
        if (be16(entry) != 0x504D)
            continue;

        uint64_t start = be32(entry + 8) * block_size; // pmPyPartStart
        uint64_t size = be32(entry + 12) * block_size; // pmPartBlkCnt
        if (start >= source->size())
            continue;

        //  An image can be cut after the last used block: keep what is there
        size = std::min(size, source->size() - start);
        partitions.push_back(std::make_shared<range_datasource_t>(source, start, size));
    }

    return partitions;
}
