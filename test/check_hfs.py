"""Checks every structure of an HFS disk. Written apart from retroscope's code, so that both can't have the same mistake.
Only for disks whose files are in one piece, as those that retroscope makes."""
import ctypes
import hashlib
import struct
import sys

try:  # the Mac's own order of names, still in macOS
    core = ctypes.CDLL("/System/Library/Frameworks/CoreServices.framework/CoreServices")
    core.RelString.restype = ctypes.c_short

    def compare(a, b):
        return core.RelString(bytes([len(a)]) + a, bytes([len(b)]) + b, 0, 1)
except (OSError, AttributeError):  # enough for names in ASCII letters
    def compare(a, b):
        return (a.upper() > b.upper()) - (a.upper() < b.upper())

NODE = 512


class Tree:
    """Walks a B-tree from its root, and checks every link, key and count on the way"""

    def __init__(self, raw, key_length, need):
        self.nodes = [raw[i:i + NODE] for i in range(0, len(raw), NODE)]
        self.key_length, self.need = key_length, need
        self.leaves, self.seen, self.levels = [], {0}, {}
        depth, root, count, first, last, size, key, total, free = struct.unpack(">HIIIIHHII", self.nodes[0][14:44])
        need((size, key, total) == (NODE, key_length, len(self.nodes)), "tree header")
        if depth:
            self.walk(root, depth)
        for height, level in self.levels.items():
            numbers = [number for number, _, _ in level]
            need([f for _, f, _ in level] == numbers[1:] + [0] and [b for _, _, b in level] == [0] + numbers[:-1], "tree links")
            if height == 1:
                need((first, last) == (numbers[0], numbers[-1]), "first and last leaf")
        need(count == len(self.leaves) and free == total - len(self.seen), "tree counts")
        used = {i for i in range(total) if self.nodes[0][248 + i // 8] >> (7 - i % 8) & 1}
        need(used == self.seen, "tree map")

    def walk(self, number, height):
        node = self.nodes[number]
        following, previous, kind, node_height, count, _ = struct.unpack(">IIbBHH", node[:14])
        self.need(number not in self.seen and node_height == height and kind == (-1 if height == 1 else 0), f"node {number}")
        self.seen.add(number)
        self.levels.setdefault(height, []).append((number, following, previous))
        offsets = [struct.unpack(">H", node[NODE - 2 - 2 * i:NODE - 2 * i])[0] for i in range(count + 1)]
        self.need(offsets[0] == 14 and offsets == sorted(offsets) and offsets[-1] <= NODE - 2 * (count + 1), f"offsets of node {number}")
        records = [node[a:b] for a, b in zip(offsets, offsets[1:])]
        if height == 1:
            self.leaves += records
        else:
            for record in records:
                child = self.walk(struct.unpack(">I", record[self.key_length + 1:])[0], height - 1)
                self.need(len(record) == self.key_length + 5 and record[1:7 + record[6]] == child[1:7 + child[6]], "key of an index")
        return records[0]


def check_hfs(disk):
    """Returns (problems, name, files, folders). files: {path: (32 bytes of the Finder, dates, locked, data, rsrc)}"""
    problems = []

    def need(condition, what):
        if not condition:
            problems.append(what)

    info = disk[1024:1536]
    need(info[:2] == b"BD" and disk[-1024:-512] == info, "main block and its copy")
    root_files, map_start, _, block_count, block_size, _, start, next_id, free = struct.unpack(">HHHHIIHIH", info[12:36])
    root_folders, file_count, folder_count = struct.unpack(">HII", info[82:92])
    need(start * NODE + block_count * block_size + 1024 <= len(disk), "the blocks fit on the disk")
    used = [0] * block_count

    def fork(extents, size, name):
        content = b""
        for first, count in zip(extents[::2], extents[1::2]):
            for block in range(first, first + count):
                need(block < block_count and not used[block], f"{name}: block {block} used twice")
                used[block] = 1
            content += disk[start * NODE + first * block_size:start * NODE + (first + count) * block_size]
        need(size <= len(content) < size + block_size, f"{name}: size")
        return content[:size]

    size, *extents = struct.unpack(">I6H", info[130:146])
    need(Tree(fork(extents, size, "extents"), 7, need).leaves == [], "no more extents")
    size, *extents = struct.unpack(">I6H", info[146:162])
    previous, folders, threads, files, children = None, {}, {}, [], {}
    for record in Tree(fork(extents, size, "catalog"), 37, need).leaves:
        parent, name = struct.unpack(">I", record[2:6])[0], record[7:7 + record[6]]
        need(record[0] == 6 + len(name), "length of a key")
        value = record[(2 + record[0]) & ~1:]
        need(not previous or previous[0] < parent or (previous[0] == parent and compare(previous[1], name) < 0), f"order of {name}")
        previous = (parent, name)
        need(len(value) == {1: 70, 2: 102, 3: 46}.get(value[0]), f"size of the record of {name}")
        if value[0] == 3:
            threads[parent] = (struct.unpack(">I", value[10:14])[0], value[15:15 + value[14]])
            continue
        children[parent] = children.get(parent, 0) + 1
        if value[0] == 1:
            folders[struct.unpack(">I", value[6:10])[0]] = (parent, name, struct.unpack(">H", value[4:6])[0], value[10:18], value[22:54])
        else:
            files.append((parent, name, value))
    need(threads == {number: folder[:2] for number, folder in folders.items()}, "threads")
    need(folders[2][:2] == (1, info[37:37 + info[36]]), "root folder")
    need(all(folder[2] == children.get(number, 0) for number, folder in folders.items()), "number of items in the folders")
    need((root_files, root_folders, file_count, folder_count) ==
         (sum(f[0] == 2 for f in files), sum(f[0] == 2 for f in folders.values()), len(files), len(folders) - 1), "counts")
    numbers = [struct.unpack(">I", value[20:24])[0] for _, _, value in files] + list(folders)
    need(len(set(numbers)) == len(numbers) and max(numbers) < next_id, "numbers of the files")

    def path(number):
        return b"" if number == 2 else path(folders[number][0]) + folders[number][1] + b":"

    result = {}
    for parent, name, value in files:
        data_size, data_space, _, rsrc_size, rsrc_space = struct.unpack(">IIHII", value[26:44])
        data_extents, rsrc_extents = struct.unpack(">6H", value[74:86]), struct.unpack(">6H", value[86:98])
        need((data_space, rsrc_space) == (sum(data_extents[1::2]) * block_size, sum(rsrc_extents[1::2]) * block_size), f"{name}: space")
        result[path(parent) + name] = (value[4:20] + value[56:72], value[44:52], value[2] & 1,
                                       fork(data_extents, data_size, name), fork(rsrc_extents, rsrc_size, name))
    need([disk[map_start * NODE + i // 8] >> (7 - i % 8) & 1 for i in range(block_count)] == used and free == block_count - sum(used), "map of the blocks")
    return problems, info[37:37 + info[36]], result, {path(number): folder[3:] for number, folder in folders.items()}


if __name__ == "__main__":
    for name in sys.argv[1:]:
        with open(name, "rb") as file:
            found, volume, content, _ = check_hfs(file.read())
        print("BAD" if found else "OK ", name, volume.decode("mac_roman"), len(content), "files", found[:5])
        for path, (_, _, _, data, rsrc) in content.items() if "-v" in sys.argv else []:
            print("   ", path.decode("mac_roman"), hashlib.md5(data).hexdigest(), hashlib.md5(rsrc).hexdigest())
