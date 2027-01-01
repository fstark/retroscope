"""Makes small disks for the tests: MFS and HFS, with files in as many pieces as we want."""
import struct

BLOCK = 512
DATE = 2541890096  # 1984-07-19


def pstring(text, size=0):
    raw = text.encode("mac_roman")
    return (bytes([len(raw)]) + raw).ljust(size, b"\0")


def resource_fork(resources):
    """resources: list of (type, id, data)"""
    data, types = b"", {}
    for kind, number, content in resources:
        types.setdefault(kind, []).append((number, len(data)))
        data += struct.pack(">I", len(content)) + content
    type_list, references = struct.pack(">H", len(types) - 1), b""
    start = 2 + 8 * len(types)
    for kind, items in types.items():
        type_list += kind + struct.pack(">HH", len(items) - 1, start + len(references))
        for number, offset in items:
            references += struct.pack(">hHII", number, 0xFFFF, offset, 0)
    map_ = bytes(24) + struct.pack(">HH", 28, 28 + len(type_list) + len(references)) + type_list + references
    return struct.pack(">IIII", 256, 256 + len(data), len(data), len(map_)).ljust(256, b"\0") + data + map_


def mfs(files, step=1, blocks=391):
    """files: list of (name, type, creator, data, rsrc). step > 1 puts each file in pieces."""
    area, map_, used = bytearray(blocks * 1024), [0] * blocks, set()

    def store(content):
        count, chain, block = (len(content) + 1023) // 1024, [], 0
        while len(chain) < count:
            if block >= blocks:
                block = 0
                while block in used:
                    block += 1
            if block not in used:
                chain.append(block)
                used.add(block)
                block += step
            else:
                block += 1
        if step > 1:
            chain.reverse()  # not even in order
        for i, block in enumerate(chain):
            area[block * 1024:block * 1024 + 1024] = content[i * 1024:i * 1024 + 1024].ljust(1024, b"\0")
            map_[block] = chain[i + 1] + 2 if i + 1 < len(chain) else 1
        return chain[0] + 2 if chain else 0

    directory, current = b"", b""
    for number, (name, kind, creator, data, rsrc) in enumerate(files, 1):
        entry = struct.pack(">BB4s4sHIHIHIIHIIII", 0x80, 0, kind, creator, 0, 0, 0, number,
                            store(data), len(data), len(data), store(rsrc), len(rsrc), len(rsrc), DATE, DATE)
        entry += pstring(name)
        entry += b"\0" * (len(entry) & 1)
        if len(current) + len(entry) > BLOCK:
            directory, current = directory + current.ljust(BLOCK, b"\0"), b""
        current += entry
    directory = (directory + current.ljust(BLOCK, b"\0")).ljust(12 * BLOCK, b"\0")
    info = struct.pack(">HIIHHHHHIIHIH", 0xD2D7, DATE, 0, 0, len(files), 4, 12, blocks, 1024, 8192, 16, len(files) + 1, 0)
    info += pstring("Test MFS", 28)
    bits = "".join(f"{entry:012b}" for entry in map_).ljust(blocks * 12 + 8, "0")
    info += int(bits[:blocks * 12 // 8 * 8 + 8], 2).to_bytes(blocks * 12 // 8 + 1, "big")
    return bytes(1024) + info.ljust(1024, b"\0") + directory + bytes(area)


def btree(leaves, size, node_count):
    """leaves: list of lists of records"""
    def node(kind, records, following=0):
        body, offsets = b"", []
        for record in records:
            offsets.append(14 + len(body))
            body += record
        offsets.append(14 + len(body))
        raw = struct.pack(">IIbBHH", following, 0, kind, 1 if kind < 0 else 0, len(records), 0) + body
        assert len(raw) + 2 * len(offsets) <= BLOCK
        return raw.ljust(BLOCK - 2 * len(offsets), b"\0") + b"".join(struct.pack(">H", o) for o in reversed(offsets))

    header = struct.pack(">HIIIIHHII", 1, 1, 0, 1 if leaves else 0, len(leaves), BLOCK, 37, node_count, 0)
    raw = node(1, [header.ljust(106, b"\0"), bytes(128), bytes(256)][:3])
    for i, records in enumerate(leaves, 1):
        raw += node(-1, records, i + 1 if i < len(leaves) else 0)
    return raw.ljust(size, b"\0")


def hfs(files, step=1, blocks=1600, loop=False, catalog_size=48):
    """files: list of (path, type, creator, data, rsrc), with a path like "Folder:Name".
    step > 1 leaves gaps between the blocks of each file, and between those of the catalog."""
    area = bytearray(blocks * BLOCK)
    end = 16 + catalog_size
    used = set(range(end))  # extents file 0-15, then the catalog

    def store(content):
        chain, block = [], end
        while len(chain) < (len(content) + BLOCK - 1) // BLOCK:
            while block in used:
                block += 1
            chain.append(block)
            used.add(block)
            block += step
        for i, block in enumerate(chain):
            area[block * BLOCK:block * BLOCK + BLOCK] = content[i * BLOCK:i * BLOCK + BLOCK].ljust(BLOCK, b"\0")
        extents = []
        for block in chain:
            if extents and sum(extents[-1]) == block:
                extents[-1][1] += 1
            else:
                extents.append([block, 1])
        return extents

    def packed(extents):
        return b"".join(struct.pack(">HH", *e) for e in (extents + [[0, 0]] * 3)[:3])

    def key(parent, name):
        raw = struct.pack(">BI", 0, parent) + pstring(name)
        raw = bytes([len(raw)]) + raw
        return raw + b"\0" * (len(raw) & 1)

    catalog, overflow = [], []
    folders = {"": 2}
    catalog.append((1, "", key(1, "Test HFS") + struct.pack(">HHHIIII", 0x100, 0, 0, 2, DATE, DATE, 0).ljust(70, b"\0")))
    number = 16
    for path, kind, creator, data, rsrc in files:
        *parents, name = path.split(":")
        here = ""
        for folder in parents:
            inner = here + folder + ":"
            if inner not in folders:
                folders[inner], number = number, number + 1
                catalog.append((folders[here], folder, key(folders[here], folder)
                                + struct.pack(">HHHIIII", 0x100, 0, 0, folders[inner], DATE, DATE, 0).ljust(70, b"\0")))
            here = inner
        forks = []
        for fork, content in ((0, data), (0xFF, rsrc)):
            extents = store(content)
            forks.append(extents)
            position = sum(count for _, count in extents[:3])
            for i in range(3, len(extents), 3):
                overflow.append(struct.pack(">BBIH", 7, fork, number, position) + packed(extents[i:i + 3]))
                position += sum(count for _, count in extents[i:i + 3])
        record = struct.pack(">HBB4s4sHIHIHIIHIIIII", 0x200, 0, 0, kind, creator, 0, 0, 0, number,
                             0, len(data), len(data), 0, len(rsrc), len(rsrc), DATE, DATE, 0)
        record += bytes(16) + b"\0\0" + packed(forks[0]) + packed(forks[1]) + bytes(4)
        assert len(record) == 102
        catalog.append((folders[here], name, key(folders[here], name) + record))
        number += 1

    def leaves(records, count):
        return [records[i:i + count] for i in range(0, len(records), count)]

    catalog.sort(key=lambda item: (item[0], item[1].lower()))
    area[0:16 * BLOCK] = btree(leaves(overflow, 20), 16 * BLOCK, 16)
    area[16 * BLOCK:end * BLOCK] = btree(leaves([r for _, _, r in catalog], 3), catalog_size * BLOCK, catalog_size)
    if loop:  # the last leaf points to the first one
        last = 16 + len(leaves(catalog, 3))
        area[last * BLOCK:last * BLOCK + 4] = struct.pack(">I", 1)

    # A catalog in many pieces: its blocks swap places two by two
    pieces = [[16, catalog_size]]
    if step > 1:
        pieces = [[block ^ 1, 1] for block in range(16, end)]
        area[16 * BLOCK:end * BLOCK] = b"".join(area[(block ^ 1) * BLOCK:(block ^ 1) * BLOCK + BLOCK] for block in range(16, end))
        overflow = [struct.pack(">BBIH", 7, 0, 4, i) + packed(pieces[i:i + 3]) for i in range(3, catalog_size, 3)] + overflow
        area[0:16 * BLOCK] = btree(leaves(overflow, 20), 16 * BLOCK, 16)

    info = struct.pack(">HIIHHHHHIIHIH", 0x4244, DATE, DATE, 0, len(files), 3, 0, blocks, BLOCK, 2048, 5, number, 0)
    info += pstring("Test HFS", 28) + bytes(130 - 64)
    info += struct.pack(">I", 16 * BLOCK) + packed([[0, 16]]) + struct.pack(">I", catalog_size * BLOCK) + packed(pieces)
    return bytes(1024) + info.ljust(512, b"\0") + bytes(2 * BLOCK) + bytes(area)


def diskcopy(disk, extra=b""):
    """A DiskCopy 4.2 image, with its tags"""
    tags = bytes(len(disk) // BLOCK * 12)
    return pstring("Image", 64) + struct.pack(">IIIIBBH", len(disk), len(tags), 0, 0, 0, 0x02, 0x0100) + disk + tags + extra


def partitioned(disks, block=BLOCK, gap=0):
    """A disk with a partition map. gap adds empty blocks before the last partition."""
    entries, content, position = [], b"", 16
    for i, disk in enumerate(disks):
        if i == len(disks) - 1:
            position += gap
        size = (len(disk) + block - 1) // block
        entries.append((position, size))
        content += disk.ljust(size * block, b"\0")
        position += size
    raw = b"ER".ljust(block, b"\0")
    for start, size in entries:
        raw += struct.pack(">HHIII32s32s", 0x504D, 0, len(entries), start, size, b"Disk", b"Apple_HFS").ljust(block, b"\0")
    return raw.ljust(16 * block, b"\0"), content, entries


def adc(data):
    """Compresses with runs of bytes, and both kinds of copies for what repeats"""
    out, i = b"", 0
    while i < len(data):
        best = (0, 0)
        for distance in (1, 7, 512, 1024, 5000):
            length = 0
            while distance <= i and i + length < len(data) and length < 67 and data[i + length] == data[i + length - distance]:
                length += 1
            best = max(best, (length, distance))
        length, distance = best
        if 3 <= length <= 18 and distance <= 1024:
            out += bytes([(length - 3) << 2 | (distance - 1) >> 8, (distance - 1) & 255])
        elif length >= 4:
            out += bytes([0x40 | (length - 4)]) + struct.pack(">H", distance - 1)
        else:
            length = 1
            out += bytes([0x80, data[i]])
        i += length
    return out


def diskcopy6(disk, method=0x83):
    """A DiskCopy 6 image: (data fork, resource fork). Its parts are compressed, plain and empty in turn."""
    data, entries, sectors = b"", b"", len(disk) // BLOCK
    for i, start in enumerate(range(0, sectors, 40)):
        part = disk[start * BLOCK:(start + 40) * BLOCK]
        kind, stored = (0, b"") if not any(part) else (2, part) if i % 2 else (method, adc(part))
        entries += struct.pack(">III", start << 8 | kind, len(data), len(stored))
        data += stored
    entries += struct.pack(">III", sectors << 8 | 0xFF, len(data), 0)
    header = struct.pack(">HH", 10, 0) + pstring("Image", 64) + struct.pack(">IIIII", sectors, 512, 0, 0, 0)
    header = header.ljust(124, b"\0") + struct.pack(">I", len(entries) // 12)
    return data, resource_fork([(b"bcem", 128, header + entries)])


def split(name, archive, sizes, resources=b""):
    """An archive cut in parts, as StuffIt does for floppies. The last part has what is left."""
    joined, parts = resources + archive, []
    header = pstring(name, 64) + b"SITDSIT!\0\0" + struct.pack(">IIII", 2822666400, 2822666400, len(resources), len(archive))
    for i, size in enumerate([*sizes, None]):
        piece, joined = (joined, b"") if size is None else (joined[:size], joined[size:])
        parts.append(b"\x41\xA7" + struct.pack(">H", i + 1) + header + struct.pack(">IH", 1000 + i, 0) + piece)
    return parts


def apple_double(kind, creator, rsrc):
    info = (kind + creator).ljust(32, b"\0")
    return struct.pack(">II16xHIIIIII", 0x00051607, 0x20000, 2, 9, 50, 32, 2, 82, len(rsrc)) + info + rsrc
