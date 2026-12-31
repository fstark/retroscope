#include "hfs/hfs_writer.h"

#include "hfs/mac_hfs.h"
#include "utils.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <cstring>
#include <format>
#include <iostream>
#include <set>
#include <stdexcept>

static const uint32_t sector = 512;
static const size_t longest_name = 31, longest_disk_name = 27;
static const uint32_t root_id = 2, first_free_id = 16;

using bytes_t = std::vector<uint8_t>;

//  Not inline: Apple clang 21 with -O2 believes that the parent given to add_folder() is always 1 or 2 (its IPSCCP
//  step), and then doesn't write the high bytes of the others. GCC is right. test_extract notices it.
[[gnu::noinline]] static void put(bytes_t &to, uint64_t value, int size)
{
    for (int i = size - 1; i >= 0; i--)
        to.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

static void put(bytes_t &to, const uint8_t *from, size_t size) { to.insert(to.end(), from, from + size); }

// ---- Names

//  The order of the letters in a catalog, as RelString of the Mac gives it. A Mac doesn't find a file that
//  isn't at its place. Letters with the same number are the same one, in upper and lower case.
static const uint8_t letter_order[256] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
    16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
    32, 34, 35, 40, 41, 42, 43, 44, 47, 48, 49, 50, 51, 52, 53, 54,
    55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70,
    71, 72, 88, 90, 94, 96, 103, 105, 107, 109, 115, 117, 119, 121, 123, 127,
    141, 143, 145, 147, 150, 152, 159, 161, 163, 165, 168, 170, 171, 172, 173, 174,
    84, 72, 88, 90, 94, 96, 103, 105, 107, 109, 115, 117, 119, 121, 123, 127,
    141, 143, 145, 147, 150, 152, 159, 161, 163, 165, 168, 175, 176, 177, 178, 179,
    76, 80, 92, 98, 125, 129, 154, 85, 74, 86, 76, 78, 80, 92, 98, 100,
    101, 102, 111, 112, 113, 114, 125, 137, 138, 139, 129, 131, 156, 157, 158, 154,
    180, 181, 182, 183, 184, 185, 186, 149, 187, 188, 189, 190, 191, 192, 82, 133,
    193, 194, 195, 196, 197, 198, 199, 200, 201, 202, 203, 87, 140, 204, 82, 133,
    205, 206, 207, 208, 209, 210, 211, 38, 39, 212, 32, 74, 78, 131, 135, 135,
    213, 214, 36, 37, 45, 46, 215, 216, 167, 217, 218, 219, 220, 221, 222, 223,
    224, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234, 235, 236, 237, 238, 239,
    240, 241, 242, 243, 244, 245, 246, 247, 248, 249, 250, 251, 252, 253, 254, 255};

//  Two names with the same key are the same name for a Mac
static std::string sort_key(const std::string &name)
{
    std::string key;
    for (unsigned char c : name)
        key += static_cast<char>(letter_order[c]);
    return key;
}

//  A name in MacRoman that HFS accepts, and that isn't in the folder yet
static std::string valid_name(const std::string &name, size_t longest, std::set<std::string> &taken)
{
    std::string wanted = to_macroman(name), result = wanted;
    std::replace(result.begin(), result.end(), ':', '-');
    if (result.empty())
        result = "Untitled";
    result.resize(std::min(result.size(), longest));
    for (int i = 2; !taken.insert(sort_key(result)).second; i++)
    {
        auto number = std::format(" {}", i);
        result = result.substr(0, longest - number.size()) + number;
    }
    if (result != wanted)
        std::cerr << std::format("Note: \"{}\" is now called \"{}\", as HFS can't have this name here\n", name, from_macroman(result));
    return result;
}

// ---- Trees

struct record_t
{
    uint32_t parent;
    std::string name; ///< In MacRoman
    bytes_t data;
};

//  The name is after its length, and padded for a record to start at an even address
static bytes_t catalog_key(uint32_t parent, const std::string &name, bool is_index)
{
    bytes_t key;
    put(key, is_index ? 37 : 6 + name.size(), 1);
    put(key, 0, 1);
    put(key, parent, 4);
    put(key, name.size(), 1);
    put(key, reinterpret_cast<const uint8_t *>(name.data()), name.size());
    key.resize(is_index ? 38 : (key.size() + 1) & ~size_t(1));
    return key;
}

//  All the nodes of a tree but its header, which is node 0
struct tree_t
{
    std::vector<bytes_t> nodes;
    uint32_t depth = 0, root = 0, first_leaf = 0, last_leaf = 0, record_count = 0;
};

static tree_t make_catalog(const std::vector<record_t> &records)
{
    struct entry_t
    {
        uint32_t parent;
        std::string name;
        bytes_t bytes;
    };
    std::vector<entry_t> level;
    for (const auto &record : records)
    {
        auto bytes = catalog_key(record.parent, record.name, false);
        put(bytes, record.data.data(), record.data.size());
        level.push_back({record.parent, record.name, std::move(bytes)});
    }

    tree_t tree;
    tree.record_count = records.size();
    while (true)
    {
        tree.depth++;
        std::vector<std::vector<const entry_t *>> groups;
        size_t used = 0;
        for (const auto &entry : level)
        {
            size_t needed = entry.bytes.size() + 2; // with its offset
            if (groups.empty() || used + needed > sector)
            {
                groups.emplace_back();
                used = sizeof(BTNodeDescriptor) + 2;
            }
            groups.back().push_back(&entry);
            used += needed;
        }

        const uint32_t first = tree.nodes.size() + 1;
        std::vector<entry_t> above;
        for (size_t i = 0; i < groups.size(); i++)
        {
            bytes_t node;
            put(node, i + 1 < groups.size() ? first + i + 1 : 0, 4);
            put(node, i ? first + i - 1 : 0, 4);
            put(node, static_cast<uint8_t>(tree.depth == 1 ? ndLeafNode : ndIndxNode), 1);
            put(node, tree.depth, 1);
            put(node, groups[i].size(), 2);
            put(node, 0, 2);
            std::vector<size_t> offsets;
            for (const auto *entry : groups[i])
            {
                offsets.push_back(node.size());
                put(node, entry->bytes.data(), entry->bytes.size());
            }
            offsets.push_back(node.size());
            node.resize(sector);
            for (size_t j = 0; j < offsets.size(); j++)
            {
                node[sector - 2 * j - 2] = static_cast<uint8_t>(offsets[j] >> 8);
                node[sector - 2 * j - 1] = static_cast<uint8_t>(offsets[j]);
            }
            tree.nodes.push_back(std::move(node));

            auto pointer = catalog_key(groups[i][0]->parent, groups[i][0]->name, true);
            put(pointer, first + i, 4);
            above.push_back({groups[i][0]->parent, groups[i][0]->name, std::move(pointer)});
        }
        if (tree.depth == 1)
        {
            tree.first_leaf = first;
            tree.last_leaf = first + groups.size() - 1;
        }
        if (groups.size() == 1)
        {
            tree.root = first;
            return tree;
        }
        level = std::move(above);
    }
}

//  The header, then the nodes
static bytes_t file_from_tree(const tree_t &tree, uint16_t key_length, uint32_t node_count)
{
    bytes_t file;
    put(file, 0, 8);
    put(file, ndHdrNode, 1);
    put(file, 0, 1);
    put(file, 3, 2);
    put(file, 0, 2);
    put(file, tree.depth, 2);
    put(file, tree.root, 4);
    put(file, tree.record_count, 4);
    put(file, tree.first_leaf, 4);
    put(file, tree.last_leaf, 4);
    put(file, sector, 2);
    put(file, key_length, 2);
    put(file, node_count, 4);
    const uint32_t used = tree.nodes.size() + 1;
    put(file, node_count - used, 4);
    file.resize(sector);
    const size_t map_start = 248;
    for (uint32_t i = 0; i < used; i++)
        file[map_start + i / 8] |= 0x80 >> (i % 8);
    const uint16_t offsets[] = {14, 120, map_start, sector - 8};
    for (int i = 0; i < 4; i++)
    {
        file[sector - 2 * i - 2] = static_cast<uint8_t>(offsets[i] >> 8);
        file[sector - 2 * i - 1] = static_cast<uint8_t>(offsets[i]);
    }
    for (const auto &node : tree.nodes)
        put(file, node.data(), node.size());
    file.resize(size_t(node_count) * sector);
    return file;
}

// ---- The disk

namespace
{
    struct extent_t
    {
        uint16_t start = 0, count = 0;
    };

    class disk_maker_t
    {
        std::vector<record_t> records_;
        uint32_t next_id_ = first_free_id, next_block_ = 0, block_size_ = sector;
        uint32_t file_count_ = 0, folder_count_ = 0;
        bytes_t area_; ///< The allocation blocks

        static uint64_t space_for(const hfs_item_t &item, uint32_t block_size)
        {
            uint64_t space = (item.data.size() + block_size - 1) / block_size * block_size + (item.rsrc.size() + block_size - 1) / block_size * block_size;
            for (const auto &child : item.children)
                space += space_for(child, block_size);
            return space;
        }

        static size_t record_count(const hfs_item_t &item)
        {
            size_t count = item.is_folder ? 2 : 1;
            for (const auto &child : item.children)
                count += record_count(child);
            return count;
        }

        extent_t store(const bytes_t &content)
        {
            if (content.empty())
                return {};
            extent_t extent{static_cast<uint16_t>(next_block_), static_cast<uint16_t>((content.size() + block_size_ - 1) / block_size_)};
            std::copy(content.begin(), content.end(), area_.begin() + size_t(next_block_) * block_size_);
            next_block_ += extent.count;
            return extent;
        }

        static void put_extents(bytes_t &to, extent_t extent)
        {
            put(to, extent.start, 2);
            put(to, extent.count, 2);
            put(to, 0, 8);
        }

        //  These are numbers of the old disk: a folder, a comment, an icon
        static std::array<uint8_t, 32> without_old_references(const finder_details_t &details, bool is_folder)
        {
            auto info = details.info;
            auto clear = [&info](size_t from, size_t size) { std::fill_n(info.begin() + from, size, 0); };
            info[9] &= ~1; // is on the desktop
            if (is_folder)
                clear(20, 4); // open folders
            else
            {
                clear(14, 2); // number of a folder, the desktop or the trash
                clear(16, 2); // icon
                //  On a floppy, the Finder of System 7 only collects the icons of what it sees for the first time
                if (info[8] & 0x20)
                    info[8] &= ~1;
            }
            clear(26, 6); // comment, and folder to put it back
            return info;
        }

        void add_folder(uint32_t parent, uint32_t id, const std::string &name, const hfs_item_t &item)
        {
            bytes_t folder;
            put(folder, kHFSFolderRecord, 2);
            put(folder, 0, 2);
            put(folder, item.children.size(), 2);
            put(folder, id, 4);
            put(folder, item.created, 4);
            put(folder, item.modified, 4);
            put(folder, 0, 4);
            put(folder, without_old_references(item.details, true).data(), 32);
            put(folder, 0, 8);
            put(folder, 0, 8);
            records_.push_back({parent, name, std::move(folder)});

            bytes_t thread;
            put(thread, kHFSFolderThreadRecord, 2);
            put(thread, 0, 8);
            put(thread, parent, 4);
            put(thread, name.size(), 1);
            put(thread, reinterpret_cast<const uint8_t *>(name.data()), name.size());
            thread.resize(46);
            records_.push_back({id, "", std::move(thread)});

            std::set<std::string> taken;
            for (const auto &child : item.children)
            {
                auto child_name = valid_name(child.name, longest_name, taken);
                if (child.is_folder)
                {
                    folder_count_++;
                    add_folder(id, next_id_++, child_name, child);
                }
                else
                    add_file(id, child_name, child);
            }
        }

        void add_file(uint32_t parent, const std::string &name, const hfs_item_t &item)
        {
            file_count_++;
            auto data = store(item.data), rsrc = store(item.rsrc);
            bytes_t file;
            put(file, kHFSFileRecord, 2);
            put(file, item.details.is_locked ? 1 : 0, 1);
            put(file, 0, 1);
            auto info = without_old_references(item.details, false);
            put(file, info.data(), 16);
            put(file, next_id_++, 4);
            put(file, 0, 2);
            put(file, item.data.size(), 4);
            put(file, uint64_t(data.count) * block_size_, 4);
            put(file, 0, 2);
            put(file, item.rsrc.size(), 4);
            put(file, uint64_t(rsrc.count) * block_size_, 4);
            put(file, item.created, 4);
            put(file, item.modified, 4);
            put(file, 0, 4);
            put(file, info.data() + 16, 16);
            put(file, 0, 2);
            put_extents(file, data);
            put_extents(file, rsrc);
            put(file, 0, 4);
            records_.push_back({parent, name, std::move(file)});
        }

    public:
        bytes_t make(const std::string &disk_name, const hfs_item_t &root, uint64_t free_bytes)
        {
            //  A leaf has at least 3 records. The Finder adds some, and a tree has more than its leaves.
            const uint32_t most_nodes = 2048; // more would need another kind of node, for the map
            const uint64_t wanted_nodes = record_count(root) / 2 + 16;
            if (wanted_nodes > most_nodes)
                throw std::runtime_error("there are too many files for one small disk");

            uint64_t total = 0;
            uint32_t extents_nodes, catalog_nodes, map_sectors, first_block_sector, block_count;
            for (block_size_ = sector;; block_size_ *= 2)
            {
                auto content = space_for(root, block_size_);
                auto needed = content + std::max({uint64_t(65536), content / 20, free_bytes}) + (wanted_nodes + 32) * sector + 6 * sector + 2 * block_size_;
                needed += needed / block_size_ / 8 + sector; // bitmap
                const uint64_t megabyte = 1 << 20;
                total = needed <= 1600 * sector ? 1600 * sector : needed <= 2880 * sector ? 2880 * sector : (needed + megabyte - 1) / megabyte * megabyte;
                if (total / block_size_ <= 65535)
                    break;
            }
            const uint32_t sectors_per_block = block_size_ / sector;
            auto rounded = [&](uint32_t nodes) { return (nodes + sectors_per_block - 1) / sectors_per_block * sectors_per_block; };
            extents_nodes = rounded(16);
            catalog_nodes = rounded(std::clamp<uint64_t>(total / sector / 128, wanted_nodes, most_nodes));
            map_sectors = (total / block_size_ + sector * 8 - 1) / (sector * 8);
            first_block_sector = 3 + map_sectors;
            block_count = (total / sector - first_block_sector - 2) / sectors_per_block;
            area_.resize(size_t(block_count) * block_size_);

            extent_t extents_file{0, static_cast<uint16_t>(extents_nodes / sectors_per_block)};
            extent_t catalog_file{extents_file.count, static_cast<uint16_t>(catalog_nodes / sectors_per_block)};
            next_block_ = extents_file.count + catalog_file.count;

            std::set<std::string> taken;
            auto name = valid_name(disk_name, longest_disk_name, taken);
            using namespace std::chrono;
            //  A Mac keeps its local time
            auto time = system_clock::to_time_t(system_clock::now());
            struct tm local;
            localtime_r(&time, &local);
            auto now = static_cast<uint32_t>(int64_t(timegm(&local)) + 2082844800);
            hfs_item_t dated;
            const hfs_item_t *content = &root;
            if (!root.created)
            {
                dated = root;
                dated.created = dated.modified = now;
                content = &dated;
            }
            add_folder(1, root_id, name, *content);

            std::sort(records_.begin(), records_.end(), [](const record_t &a, const record_t &b)
                      { return a.parent != b.parent ? a.parent < b.parent : sort_key(a.name) < sort_key(b.name); });
            auto catalog = file_from_tree(make_catalog(records_), 37, catalog_nodes);
            auto extents = file_from_tree({}, 7, extents_nodes);
            std::copy(extents.begin(), extents.end(), area_.begin());
            std::copy(catalog.begin(), catalog.end(), area_.begin() + size_t(catalog_file.start) * block_size_);

            uint32_t root_files = 0, root_folders = 0;
            for (const auto &child : root.children)
                (child.is_folder ? root_folders : root_files)++;

            bytes_t info;
            put(info, 0x4244, 2);
            put(info, content->created, 4);
            put(info, now, 4);
            put(info, 0x0100, 2); // was ejected properly
            put(info, root_files, 2);
            put(info, 3, 2);
            put(info, 0, 2);
            put(info, block_count, 2);
            put(info, block_size_, 4);
            put(info, 4 * block_size_, 4);
            put(info, first_block_sector, 2);
            put(info, next_id_, 4);
            put(info, block_count - next_block_, 2);
            put(info, name.size(), 1);
            put(info, reinterpret_cast<const uint8_t *>(name.data()), name.size());
            info.resize(offsetof(HFSMasterDirectoryBlock, drXTClpSiz));
            put(info, extents.size(), 4);
            put(info, catalog.size(), 4);
            put(info, root_folders, 2);
            put(info, file_count_, 4);
            put(info, folder_count_, 4);
            info.resize(offsetof(HFSMasterDirectoryBlock, drXTFlSize));
            put(info, extents.size(), 4);
            put_extents(info, extents_file);
            put(info, catalog.size(), 4);
            put_extents(info, catalog_file);
            info.resize(sector);

            bytes_t disk(2 * sector); // no boot blocks
            put(disk, info.data(), info.size());
            for (uint32_t i = 0; i < map_sectors * sector; i++)
            {
                uint32_t left = next_block_ > i * 8 ? next_block_ - i * 8 : 0;
                disk.push_back(left >= 8 ? 0xFF : static_cast<uint8_t>(0xFF00 >> left));
            }
            put(disk, area_.data(), area_.size());
            disk.resize(total);
            std::copy(info.begin(), info.end(), disk.end() - 2 * sector); // the copy that repairs a disk
            return disk;
        }
    };
}

std::vector<uint8_t> make_hfs_disk(const std::string &name, const hfs_item_t &root, uint64_t free_bytes)
{
    return disk_maker_t().make(name, root, free_bytes);
}
