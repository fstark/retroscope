#include "mfs_partition.h"
#include "data/datasource.h"
#include "data/block.h"
#include "mfs/mac_mfs.h"
#include "mfs/mfs_fork.h"
#include "file/file.h"
#include "file/folder.h"
#include "file/disk.h"
#include "utils.h"
#include "report.h"
#include <cstring>
#include <algorithm>
#include <stdexcept>
#include <tuple>
#include <vector>
#include <memory>

// Free function implementation
bool is_mfs(std::shared_ptr<datasource_t> source)
{
    // Need at least 1024 + some bytes to check for MFS MDB at offset 1024
    if (source->size() < 1536)
    {
        return false;
    }

    // MFS Master Directory Block is always at offset 1024 per the specification
    block_t mdb_block = source->read_block(1024, 512);
    const MFSMasterDirectoryBlock *mdb = static_cast<const MFSMasterDirectoryBlock *>(mdb_block.data());

    // Check MFS signature (0xD2D7 in big endian)
    return be16(mdb->drSigWord) == 0xD2D7 && be32(mdb->drAlBlkSiz) != 0 && be32(mdb->drAlBlkSiz) % 512 == 0;
}

// mfs_partition_t implementation
mfs_partition_t::mfs_partition_t(std::shared_ptr<datasource_t> source)
    : source_(source), root_folder_(nullptr)
{
}

std::vector<uint8_t> mfs_partition_t::read_file_fork(const MFSDirectoryEntry *entry, bool is_resource_fork) const
{
    // Get the starting block and length for the appropriate fork
    uint16_t start_block = is_resource_fork ? be16(entry->deRsrcABlk) : be16(entry->deDataABlk);
    uint32_t fork_size = is_resource_fork ? be32(entry->deRsrcLen) : be32(entry->deDataLen);

    if (fork_size == 0)
    {
        return {}; // Empty fork
    }

    block_t mdb_block = source_->read_block(1024, 512);
    const MFSMasterDirectoryBlock *mdb = static_cast<const MFSMasterDirectoryBlock *>(mdb_block.data());

    uint32_t alloc_block_size = be32(mdb->drAlBlkSiz);
    uint64_t alloc_area_start = be16(mdb->drAlBlSt) * 512ull;
    uint32_t block_count = be16(mdb->drNmAlBlks);

    // The map follows the volume information, 64 bytes into the block. It has 12 bits for each
    // allocation block: the number of the file's next block, or 1 for its last one.
    // The first allocation block is number 2.
    uint64_t map_start = 1024 + sizeof(MFSMasterDirectoryBlock);
    block_t map_block = source_->read_block(map_start, (block_count * 3 + 1) / 2);
    const uint8_t *map = static_cast<const uint8_t *>(map_block.data());

    std::vector<uint8_t> result;
    result.reserve(fork_size);
    uint32_t block = start_block;
    while (result.size() < fork_size)
    {
        if (block < 2 || block >= block_count + 2)
        {
            throw std::runtime_error("The file is damaged: its blocks end before its size");
        }
        uint32_t index = block - 2;
        uint64_t offset = alloc_area_start + uint64_t(index) * alloc_block_size;
        uint32_t length = std::min<uint32_t>(alloc_block_size, fork_size - result.size());
        block_t content = source_->read_block(offset, length);
        const uint8_t *bytes = static_cast<const uint8_t *>(content.data());
        result.insert(result.end(), bytes, bytes + length);

        const uint8_t *entry = map + index * 3 / 2;
        block = (index & 1) ? ((entry[0] & 0x0F) << 8) | entry[1] : (entry[0] << 4) | (entry[1] >> 4);
    }
    return result;
}

std::pair<std::vector<uint8_t>, std::vector<uint8_t>> mfs_partition_t::read_file_content(const MFSDirectoryEntry *entry) const
{
    auto data_fork = read_file_fork(entry, false); // Data fork
    auto rsrc_fork = read_file_fork(entry, true);  // Resource fork

    return {std::move(data_fork), std::move(rsrc_fork)};
}

void mfs_partition_t::build_root_folder()
{
    ENTRY("");

    // Return early if already built
    if (root_folder_)
    {
        return;
    }

    // Read the Master Directory Block at offset 1024
    block_t mdb_block = source_->read_block(1024, 512);
    const MFSMasterDirectoryBlock *mdb = static_cast<const MFSMasterDirectoryBlock *>(mdb_block.data());

    // Extract directory information
    uint16_t dir_start = be16(mdb->drDirSt);
    uint16_t dir_length = be16(mdb->drBlLen);

    // Get volume name from MDB
    std::string volume_name = string_from_pstring(mdb->drVN);
    volume_name = from_macroman(volume_name);

    // Create disk and root folder
    auto disk = std::make_shared<Disk>(volume_name, source_->description(), source_);
    root_folder_ = std::make_shared<Folder>(volume_name);

    // Calculate directory offset (dir_start is in 512-byte blocks)
    uint32_t dir_offset = dir_start * 512;

    // Parse directory block by block (512 bytes each)
    rs_log("Scanning MFS directory: {} files, dir_start={}, dir_length={}", be16(mdb->drNmFls), dir_start, dir_length);

    for (uint16_t block_num = 0; block_num < dir_length; block_num++)
    {
        uint32_t block_offset = dir_offset + (block_num * 512);
        block_t dir_block = source_->read_block(block_offset, 512);
        const uint8_t *block_data = static_cast<const uint8_t *>(dir_block.data());

        rs_log("Scanning MFS directory block {} at offset {}", block_num, block_offset);

        // Parse entries within this 512-byte block
        size_t offset_in_block = 0;

        while (offset_in_block < 512)
        {
            // Ensure we have at least the fixed part of a directory entry
            if (offset_in_block + sizeof(MFSDirectoryEntry) > 512)
            {
                break;
            }

            const MFSDirectoryEntry *entry = reinterpret_cast<const MFSDirectoryEntry *>(block_data + offset_in_block);
            uint8_t name_len = entry->deNameLen;

            // Check bit 7 of flags - if clear, no more entries in this block
            if ((entry->deFlags & 0x80) == 0)
            {
                // No more entries in this block per MFS specification
                break;
            }

            // Check if we have enough space for the complete entry (including name)
            size_t total_entry_size = sizeof(MFSDirectoryEntry) + name_len;
            if (total_entry_size & 1)
            {
                total_entry_size++; // Pad to even boundary
            }

            if (offset_in_block + total_entry_size > 512)
            {
                // Entry would cross block boundary, skip to next block
                break;
            }

            // Bit 7 is set (valid entry), now check if it's a real file
            if (name_len > 0 && name_len <= 63)
            {
                // Extract filename - it starts right after the fixed structure
                const uint8_t *name_ptr = block_data + offset_in_block + sizeof(MFSDirectoryEntry);
                std::string filename(reinterpret_cast<const char *>(name_ptr), name_len);
                filename = from_macroman(filename);

                // Extract type and creator (stored in big-endian format)
                std::string type = string_from_code(be32(entry->deType));
                std::string creator = string_from_code(be32(entry->deCreator));

                // Read the actual file content. A damaged file must not hide the others.
                std::vector<uint8_t> data_content, rsrc_content;
                try
                {
                    std::tie(data_content, rsrc_content) = read_file_content(entry);
                }
                catch (const std::exception &e)
                {
                    not_read(source_->description() + " > " + volume_name + ":" + filename, e.what());
                }

                // Create File with forks
                std::unique_ptr<fork_t> data_fork;
                std::unique_ptr<fork_t> rsrc_fork;

                if (!data_content.empty())
                {
                    data_fork = std::make_unique<mfs_fork_t>(std::move(data_content));
                }
                if (!rsrc_content.empty())
                {
                    rsrc_fork = std::make_unique<mfs_fork_t>(std::move(rsrc_content));
                }

                // Create File object
                auto file = std::make_shared<File>(disk, filename, type, creator,
                                                   std::move(data_fork), std::move(rsrc_fork));

                //  Type, creator, flags, position and folder are in the same order as on HFS
                finder_details_t details;
                std::memcpy(details.info.data(), &entry->deType, 16);
                details.is_locked = entry->deFlags & 1;
                file->set_finder_details(details);
                file->set_dates(be32(entry->deCrDate), be32(entry->deMdDate));

                // Add file to root folder
                root_folder_->add_file(file);
            }

            // Move to next entry
            offset_in_block += total_entry_size;
        }
    }
}

std::shared_ptr<Folder> mfs_partition_t::get_root_folder()
{
    if (!root_folder_)
    {
        build_root_folder();
    }
    return root_folder_;
}