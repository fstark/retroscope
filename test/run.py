#!/usr/bin/env python3
"""Tests of retroscope. Usage: test/run.py path/to/retroscope [names]"""
import hashlib
import io
import json
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

import make_disks as make
from check_hfs import check_hfs

HERE = Path(__file__).resolve().parent
random.seed(1)


def content(size):
    return random.randbytes(size)


def version(text, long_text=""):
    return struct.pack(">BBBBH", 1, 0x20, 0x80, 0, 0) + make.pstring(text) + make.pstring(long_text)


FILES = [
    ("Letter", b"TEXT", b"MACA", content(300), b""),
    ("Drawing", b"PNTG", b"MPNT", content(9000), make.resource_fork([(b"STR ", 1, make.pstring("Hi"))])),
    ("Big one", b"TEXT", b"MACA", content(30000), make.resource_fork([(b"DATA", i, content(700)) for i in range(20)])),
]
IN_FOLDER = [("Work:Old:" + f[0] if i else f[0], *f[1:]) for i, f in enumerate(FILES)]


class Failed(Exception):
    pass


def check(value, expected, what):
    if value != expected:
        raise Failed(f"{what}: {value!r} instead of {expected!r}")


def run(*arguments):
    done = subprocess.run([PROGRAM, *map(str, arguments)], capture_output=True, text=True, timeout=60)
    check(done.returncode, 0, "exit code, with " + done.stderr[-300:])
    return done.stdout, done.stderr


def listed(path, *options):
    out, errors = run("list", "--json", *options, path)
    return [json.loads(line) for line in out.splitlines()], errors


def md5(data):
    return hashlib.md5(data).hexdigest() if data else None


def check_files(found, files, volume):
    """The files that were found are exactly these, down to their last byte"""
    got = sorted((f["path"] + ":" + f["name"], f["type"], f["creator"], f["data"], f["rsrc"], f.get("data_md5"), f.get("rsrc_md5")) for f in found)
    wanted = sorted((volume + ":" + name, t.decode(), c.decode(), len(d), len(r), md5(d), md5(r)) for name, t, c, d, r in files)
    check(got, wanted, "files")


def test_mfs(folder):
    for step in (1, 7):
        path = folder / f"mfs{step}"
        path.write_bytes(make.mfs(FILES, step))
        found, errors = listed(path)
        check_files(found, FILES, "Test MFS")
        check(errors, "", "errors")


def test_hfs(folder):
    for step in (1, 5):
        path = folder / f"hfs{step}"
        path.write_bytes(make.hfs(IN_FOLDER, step))
        found, errors = listed(path)
        check_files(found, IN_FOLDER, "Test HFS")
        check(errors, "", "errors")


def test_images_inside(folder):
    """A floppy in a DiskCopy image, in a disk, in a partition: also with bytes after its end"""
    floppy = make.mfs(FILES)
    outer = [("Images:Floppy.image", b"dImg", b"dCpy", make.diskcopy(floppy), b""),
             ("Images:Floppy.raw", b"DDim", b"DDp+", floppy, b""),
             ("Images:Floppy.padded", b"dImg", b"dCpy", make.diskcopy(floppy, b"\0" * 128), b"")]
    head, body, _ = make.partitioned([make.hfs(outer, blocks=3000)])
    path = folder / "disk"
    path.write_bytes(head + body)
    found, errors = listed(path)
    check(errors, "", "errors")
    check(len(found), 3 + 3 * len(FILES), "number of files")
    for name in ("image", "raw", "padded"):
        check_files([f for f in found if f["image"].split(" [")[0].endswith("Images:Floppy." + name)], FILES, "Test MFS")
    # A filter on the files doesn't hide the images they are in
    found, _ = listed(path, "--type=PNTG")
    check([f["name"] for f in found], ["Drawing"] * 3, "files of type PNTG")


def test_cdrom_map(folder):
    head, body, _ = make.partitioned([make.hfs(FILES)], block=2048)
    path = folder / "cd"
    path.write_bytes(head + body)
    check_files(listed(path)[0], FILES, "Test HFS")


def test_partition_after_4_gb(folder):
    disks = [make.hfs(FILES), make.hfs(FILES[:1])]
    head, body, entries = make.partitioned(disks, gap=9_000_000)
    path = folder / "large"
    with open(path, "wb") as file:  # mostly a hole: takes no space
        file.write(head + disks[0])
        file.seek(entries[1][0] * 512)
        file.write(disks[1])
    check_files(listed(path)[0], FILES + FILES[:1], "Test HFS")


def test_damaged(folder):
    """A damaged disk is reported, and doesn't hide the ones after it"""
    (folder / "1 loop").write_bytes(make.hfs(IN_FOLDER, loop=True))
    (folder / "2 garbage").write_bytes(make.hfs(FILES)[:1024 + 512] + content(200000))
    (folder / "3 cut").write_bytes(make.hfs(FILES)[:50000])
    (folder / "4 not a disk").write_bytes(content(5000))
    (folder / "5 empty").write_bytes(b"")
    (folder / "6 good").write_bytes(make.hfs(FILES))
    unreadable = folder / "0 unreadable"
    unreadable.write_bytes(make.hfs(FILES))
    unreadable.chmod(0)
    found, errors = listed(folder)
    check_files([f for f in found if f["image"].endswith("6 good")], FILES, "Test HFS")
    for name in ("0 unreadable", "1 loop", "2 garbage", "4 not a disk", "5 empty"):
        check(name in errors, True, f"{name} is reported")
    cut = [f for f in found if f["image"].endswith("3 cut")]
    check([(f["name"], "error" in f) for f in cut], [("Big one", True), ("Drawing", False), ("Letter", False)], "files of the cut disk")


def test_compressed_image(folder):
    """An image of DiskCopy 6, and one compressed with a method that we don't know"""
    floppy = make.mfs(FILES)
    data, rsrc = make.diskcopy6(floppy)
    check(len(data) < len(floppy), True, "the image is compressed")
    other_data, other_rsrc = make.diskcopy6(floppy, 0x80)
    path = folder / "disk"
    path.write_bytes(make.hfs([("Good.img", b"rohd", b"ddsk", data, rsrc), ("Unknown.img", b"rohd", b"ddsk", other_data, other_rsrc)], blocks=3000))
    found, errors = listed(path)
    check_files([f for f in found if " > " in f["image"]], FILES, "Test MFS")
    check("KenCode" in errors and "Unknown.img" in errors and "Good.img" not in errors, True, "errors: " + errors)


def test_archive(folder):
    """A floppy image in an archive, beside an application, on a disk. The archive is a Zip, as Python can make one."""
    if not shutil.which("unar"):
        print("skip  test_archive: needs the unar program")
        return
    application = make.resource_fork([(b"vers", 1, version("4.5")), (b"CODE", 0, content(100))])
    packed = io.BytesIO()
    with zipfile.ZipFile(packed, "w") as archive:
        archive.writestr("Folder/With data", b"some")
        archive.writestr("__MACOSX/Folder/._With data", make.apple_double(b"TEXT", b"ttxt", application))
        archive.writestr("__MACOSX/Folder/._Appliqué", make.apple_double(b"APPL", b"APPQ", application))
        archive.writestr("Folder/Floppy", make.mfs(FILES))
    path = folder / "disk"
    path.write_bytes(make.hfs([("Things.zip", b"ZIP ", b"ZIP ", packed.getvalue(), b"")]))
    found, errors = listed(path)
    check(errors, "", "errors")
    inside = {f["name"]: f for f in found}
    check_files([f for f in found if f["image"].endswith("Floppy")], FILES, "Test MFS")
    check((inside["With data"]["type"], inside["With data"]["data"], inside["With data"]["rsrc"]), ("TEXT", 4, len(application)), "file with both forks")
    program = inside["Appliqué"]  # has no data fork: unar only writes its companion file
    check((program["path"], program["type"], program["creator"], program["version"], program["rsrc_md5"]),
          ("Things.zip:Folder", "APPL", "APPQ", "4.5", md5(application)), "application in the archive")


def test_split_archive(folder):
    """A floppy image cut in three, on floppies that aren't in order, and with some parts there twice"""
    one, two, three = make.split("Tutorial", make.mfs(FILES), (100000, 120), b"some resources")
    def floppy(*parts):
        return make.hfs([(name, b"Seg1", b"SIT!", part, b"") for name, part in parts])
    images = [("Disk 1", floppy(("Tutorial.3", three))), ("Disk 2", floppy(("Tutorial.1", one), ("Tutorial.1 copy", one))),
              ("Disk 3", floppy(("Tutorial.2", two))), ("Disk 4", floppy(("Again.1", one), ("Again.3", three)))]
    path = folder / "disk"
    path.write_bytes(make.hfs([(name, b"dImg", b"dCpy", image, b"") for name, image in images], blocks=8000))
    found, errors = listed(path)
    check(errors, "", "errors")
    check_files([f for f in found if f["path"].startswith("Test MFS")], FILES, "Test MFS")
    # Without the second part
    path.write_bytes(make.hfs([(name, b"dImg", b"dCpy", image, b"") for name, image in images if name != "Disk 3"], blocks=8000))
    found, errors = listed(path)
    check([f for f in found if f["path"].startswith("Test MFS")], [], "files of an archive that misses a part")
    check([part in errors for part in ("Tutorial.1", "Tutorial.3", "split archive")], [True] * 3, "the parts are reported")


def test_archives_are_reported(folder):
    files = [("Tool.sit", b"SITD", b"SIT!", b"SIT!" + bytes(6) + b"rLau" + content(500), b""),
             ("New.sit", b"SITD", b"SIT!", b"StuffIt (c)1997-1999 Aladdin" + content(500), b""),
             ("Game.cpt", b"PACT", b"CPCT", content(500), b""),
             ("Demo.sea", b"APPL", b"EXTR", b"\1\1\0\0" + struct.pack(">I", 300) + content(500), b""),
             ("Product", b"APPL", b"VIS3", b"SVCT" + content(500), b""),
             ("Installer", b"APPL", b"????", content(40000), b""),
             ("Text.hqx", b"TEXT", b"ttxt", b"(This file must be converted with BinHex 4.0)" + content(50), b"")]
    path = folder / "disk"
    path.write_bytes(make.hfs(files))
    found, errors = listed(path)
    check(len(found), len(files), "files")
    for name, *_ in files:
        check(f"Test HFS:{name}" in errors, True, f"{name} is reported")


def test_details(folder):
    size = struct.pack(">HII", 0, 512 * 1024, 384 * 1024)
    application = make.resource_fork([(b"vers", 1, version("1.2b3", "1.2b3, © 1988 Someone")), (b"SIZE", -1, size),
                                      (b"CODE", 0, content(16)), (b"CODE", 1, content(90))])
    signed = make.resource_fork([(b"SIGN", 0, make.pstring("Signed 2.0")), (b"CODE", 0, content(20))])
    plain = make.resource_fork([(b"PLAI", 0, b"Plain text 3.0, by a programmer in a hurry"), (b"cfrg", 0, content(20))])
    files = [("With version", b"APPL", b"VERS", b"", application), ("With signature", b"APPL", b"SIGN", b"", signed),
             ("With text", b"APPL", b"PLAI", b"", plain), ('Odd "name"\r\\', b"\xb6\xc4\0a", b"ttxt", b"x", b"")]
    path = folder / "disk"
    path.write_bytes(make.hfs(files))
    found = {f["name"]: f for f in listed(path)[0]}
    first = found["With version"]
    check((first["version"], first["version_long"], first["minimum_kb"], first["preferred_kb"]), ("1.2b3", "1.2b3, © 1988 Someone", 384, 512), "details")
    check((first["resources"], first["created"]), ({"CODE": 2, "SIZE": 1, "vers": 1}, "1984-07-19"), "details")
    check(found["With signature"]["signature"], "Signed 2.0", "signature")
    check(found["With text"]["signature"], "Plain text 3.0, by a programmer in a hurry", "signature")
    check(found['Odd "name"\r\\']["type"], "∂ƒ.a", "type")
    out, _ = run("apps", path)
    for text in ("With version | 1.2b3 | 1984-07-19 | 1 KB | needs 384 KB\n", "| Signed 2.0 |", "| PowerPC only", "3 different applications, from 3 creators"):
        check(text in out, True, f"{text!r} in {out!r}")


def test_same_content(folder):
    """Resources in another order are the same application. Empty files aren't copies of each other."""
    resources = [(b"CODE", 0, content(50)), (b"CODE", 1, content(60)), (b"DLOG", 128, content(20))]
    one, two = make.resource_fork(resources), make.resource_fork(resources[::-1])
    other = make.resource_fork(resources[:2] + [(b"DLOG", 128, content(20))])
    files = [("A:Tool", b"APPL", b"TOOL", b"", one), ("B:Tool", b"APPL", b"TOOL", b"", two), ("C:Tool", b"APPL", b"TOOL", b"", other),
             ("A:Icon", b"    ", b"    ", b"", b""), ("B:Icon", b"    ", b"    ", b"", b"")]
    path = folder / "disk"
    path.write_bytes(make.hfs(files))
    out, _ = run("apps", "--places", path)
    check(out.count("| 2 copies"), 1, "copies in " + out)
    check("2 different applications, from 1 creators" in out, True, "applications in " + out)
    out, _ = run("dups", "--content", path)
    check("Summary: 1 duplicate groups with 2 total files" in out, True, "duplicates in " + out)
    check("There are also 2 empty files" in out, True, "empty files in " + out)
    out, _ = run("list", "--group", "--content", "--type=APPL", path)
    check("Found 2 groups with a total of 3 files" in out, True, "groups in " + out)


def test_index(folder):
    """An index gives the same answers as the disks, also when they aren't there"""
    disks = folder / "disks"
    (disks / "Old").mkdir(parents=True)
    tools = [("Tool", b"APPL", b"TOOL", b"", make.resource_fork([(b"vers", 1, version(v)), (b"CODE", 0, content(50))])) for v in ("1.0", "2.0")]
    odd = ("Odd \"n\r\\é", b"\xb6\xc4\0a", b"ttxt", b"x", b"")
    (disks / "a").write_bytes(make.hfs([("A:Tool", *tools[0][1:]), ("B:Tool", *tools[0][1:]), odd, ("Empty", b"TEXT", b"ttxt", b"", b"")]))
    (disks / "Old/b").write_bytes(make.mfs(FILES))
    (disks / "c").write_bytes(content(3000))
    index = disks / "retroscope.index"
    out, errors = run("index", disks)
    check(("3 read now, 0 as before" in out, errors), (True, ""), "first index: " + out + errors)

    commands = [("apps", "--places"), ("list", "--json"), ("list", "--group", "--content"), ("dups",), ("dups", "--content"), ("apps", "--name=tool")]
    without_folder = lambda texts: [text.replace(str(disks) + "/", "") for text in texts]
    expected = [without_folder(run(*command, disks / "Old/b", disks / "a", disks / "c")) for command in commands]
    out, _ = run("index", disks)
    check("0 read now, 3 as before" in out, True, "nothing changed: " + out)
    moved = folder / "elsewhere"
    index.rename(moved)
    disks.rename(folder / "gone")
    for command, texts in zip(commands, expected):
        check(list(run(*command, moved)), texts, " ".join(command))
    check("    DATA x 20\n" in run("list", moved)[0], True, "resources are only counted in an index")
    done = subprocess.run([PROGRAM, "icon", str(moved)], capture_output=True, text=True)
    check(done.returncode, 1, "icons of an index")


def test_index_update(folder):
    index = folder / "retroscope.index"
    for name in "abc":
        (folder / name).write_bytes(make.hfs(FILES[:1]))
    run("index", folder)
    (folder / "a").write_bytes(make.hfs(FILES[:2], blocks=1700))
    (folder / "b").unlink()
    (folder / "d").write_bytes(b"not a disk")
    out, _ = run("index", folder)
    check("2 read now, 1 as before" in out and "1 aren't in the folder: kept" in out, True, "update: " + out)
    names = lambda: sorted(f["image"].split(" [")[0] + ":" + f["name"] for f in listed(index)[0])
    check(names(), ["a:Drawing", "a:Letter", "b:Letter", "c:Letter"], "files after the update")
    out, _ = run("index", "--remove-missing", "--retry", folder)
    check("1 read now, 2 as before" in out and "forgotten" in out, True, "second update: " + out)
    check(names(), ["a:Drawing", "a:Letter", "c:Letter"], "files after forgetting b")

    index.write_text('{"retroscope_index":999}\n')
    done = subprocess.run([PROGRAM, "index", str(folder)], capture_output=True, text=True)
    check((done.returncode != 0, index.read_text()), (True, '{"retroscope_index":999}\n'), "an index of another version is left alone")


def test_check(folder):
    tool = lambda text, size=50: make.resource_fork([(b"vers", 1, version(text)), (b"CODE", 0, bytes(size))])
    disks = folder / "disks"
    disks.mkdir()
    (disks / "a").write_bytes(make.hfs([("Tool", b"APPL", b"TOOL", b"", tool("1.0")), ("Note", b"TEXT", b"ttxt", b"hello", b"")]))
    run("index", f"--to={folder / 'index'}", disks)
    new = folder / "new"
    new.write_bytes(make.hfs([("Same", b"APPL", b"TOOL", b"", tool("1.0")), ("Other", b"APPL", b"TOOL", b"", tool("1.0", 60)), ("Newer", b"APPL", b"TOOL", b"", tool("2.0")),
                              ("Unknown", b"APPL", b"UNKN", b"", tool("3.0")), ("Note", b"TEXT", b"ttxt", b"hello", b""), ("Panel", b"cdev", b"PANL", b"", tool("4.0"))]))
    out, _ = run("check", folder / "index", new)
    for text in ("Same | 1.0 | already there, identical, in a", "Other | 1.0 | this version is there, but the file is different", "Newer | 2.0 | new version. There: [1.0]",
                 "Unknown | 3.0 | new application", "Other files: 1 new, 1 already there", "    Panel | 4.0 | cdev"):
        check(text in out, True, f"{text!r} in {out!r}")


def extracted(*arguments):
    """Extracts, and checks the new disk: returns its name, files, folders, and what was said"""
    out, errors = run("extract", *arguments)
    path = next(a[5:] for a in arguments if str(a).startswith("--to="))
    problems, name, files, folders = check_hfs(Path(path).read_bytes())
    check(problems, [], "structure of the disk")
    return name.decode("mac_roman"), {k.decode("mac_roman"): v for k, v in files.items()}, folders, out + errors


def test_extract(folder):
    """A folder with enough in it for a deep directory, and numbers over 255"""
    names = [f"f{i}" for i in range(250)] + ["Été", "ete", "Zoo", "A n", "ñ", "¿Qué?", "_", "[1]"]
    files = [("Apps:Tool:" + n, b"TEXT", b"ttxt", content(i * 7 % 900), b"") for i, n in enumerate(names)]
    tool = make.resource_fork([(b"CODE", 0, content(3000))])
    files += [("Apps:Tool:The Tool", b"APPL", b"TOOL", b"", tool), ("Apps:Tool:Outer:Inner:Deep", b"DATA", b"TOOL", content(70000), content(5)),
              ("Apps:Other", b"APPL", b"OTHR", b"", tool), ("Note", b"TEXT", b"ttxt", b"x", b"")]
    disk = make.hfs(files, blocks=3000, catalog_size=160)
    #  Flags: has icons, was seen, is on the desktop, has a color. Then a position, and a folder number
    old, new = b"APPLTOOL" + bytes(8), b"APPLTOOL" + bytes([0x21, 0x03, 0, 40, 0, 50, 0, 9])
    check(disk.count(old), 1, "record of the tool")
    path = folder / "disk"
    path.write_bytes(disk.replace(old, new))
    name, found, folders, said = extracted("--name=the tool", f"--to={folder / 'new.dsk'}", path)
    check(name, "Tool", "name of the disk")
    wanted = {f[0].removeprefix("Apps:Tool:"): f[3:] for f in files if f[0].startswith("Apps:Tool:")}
    check({k: v[3:] for k, v in found.items()}, wanted, "content of the disk")
    check(sorted(folders), [b"", b"Outer:", b"Outer:Inner:"], "folders")
    check(found["The Tool"][0], b"APPLTOOL" + bytes([0x20, 0x02, 0, 40, 0, 50]) + bytes(18), "what the Finder keeps")
    check(found["The Tool"][1], struct.pack(">II", make.DATE, make.DATE), "dates")
    check(f"{len(wanted)} files" in said, True, said)
    name, found, _, _ = extracted("--alone", "--creator=TOOL", f"--to={folder / 'alone.dsk'}", path)
    check((name, list(found)), ("The Tool", ["The Tool"]), "only the application")
    name, found, _, _ = extracted("--path=Test HFS:Apps:Tool:Outer", "--disk-name=Été 1", f"--to={folder / 'path.dsk'}", path)
    check((name, list(found)), ("Été 1", ["Inner:Deep"]), "a folder by its path")
    check(len((folder / "alone.dsk").read_bytes()), 819200, "size of a small disk")
    for size, least, most in ("5m", 5 << 20, 7 << 20), ("2M", 2 << 20, 4 << 20), ("900k", 900 << 10, 1440 << 10):
        name, found, _, _ = extracted("--alone", "--creator=TOOL", f"--free={size}", f"--to={folder / size}", path)
        disk = (folder / size).read_bytes()
        block, free = struct.unpack(">I", disk[1024 + 20:1024 + 24])[0], struct.unpack(">H", disk[1024 + 34:1024 + 36])[0]
        check((list(found), least <= block * free < most), (["The Tool"], True), f"free space of {size}")
    for size in "8", "0m", "k", "8g", "8mb", "-8m", "1.5m", "1001m", "99999999999m", "":
        done = subprocess.run([PROGRAM, "extract", "--creator=TOOL", f"--free={size}", f"--to={folder / 'bad.dsk'}", str(path)], capture_output=True, text=True)
        check((done.returncode, "with its unit" in done.stderr, (folder / "bad.dsk").exists()), (1, True, False), f"--free={size}")


def test_extract_floppy(folder):
    """The floppy that an application is on, inside a larger disk, is copied as it is"""
    floppy = make.mfs(FILES[:1] + [("Program with a name longer than HFS can have", b"APPL", b"PROG", content(900), content(80))])
    path = folder / "disk"
    path.write_bytes(make.hfs([("Images:Floppy", b"dImg", b"dCpy", make.diskcopy(floppy), b"")], blocks=3000))
    run("extract", "--name=program", f"--to={folder / 'whole'}", path)
    check((folder / "whole").read_bytes() == floppy, True, "the same floppy")
    _, found, _, said = extracted("--name=program", "--alone", f"--to={folder / 'alone'}", path)
    check(list(found), ["Program with a name longer than"], "short name")
    check("is now called" in said, True, said)


def test_extract_refuses(folder):
    tool = ("APPL".encode(), b"TOOL", b"", make.resource_fork([(b"CODE", 0, content(50))]))
    path, to = folder / "disk", folder / "to"
    path.write_bytes(make.hfs([("One:Tool", *tool), ("Two:Tool", *tool)]))
    large = folder / "large"
    large.write_bytes(make.hfs([("Tool", *tool)], blocks=6000))
    cut = folder / "cut"
    cut.write_bytes(make.hfs([("One:" + FILES[2][0], *FILES[2][1:]), ("One:Tool", *tool)])[:55000])
    taken = folder / "taken"
    taken.write_bytes(b"mine")
    for arguments, reason in [(["--name=tool", f"--to={to}", path], "--path"), (["--name=nothing", f"--to={to}", path], "nothing found"),
                              (["--name=tool", f"--to={to}", large], "--alone"), (["--path=Test HFS:One", f"--to={to}", cut], '"Big one" can\'t be read'),
                              (["--path=Test HFS:One", f"--to={taken}", path], "already there"),
                              (["--name=tool", path], "--to"), ([f"--to={to}", path], "--name")]:
        done = subprocess.run([PROGRAM, "extract", *map(str, arguments)], capture_output=True, text=True, timeout=60)
        check((done.returncode, reason in done.stderr, to.exists()), (1, True, False), f"{arguments}: {done.stderr}")
    check(taken.read_bytes(), b"mine", "a file that was there")


def test_command_line(folder):
    help_text, _ = run("--help")
    for word in ("apps", "--places", "--json", "--content", "unar", "MFS"):
        check(word in help_text, True, f"{word} in the help")
    done = subprocess.run([PROGRAM, "apps", "--place", str(folder)], capture_output=True, text=True)
    check((done.returncode, "--place" in done.stderr), (1, True), "a mistyped option")


def test_samples(_):
    for name, count in (("sample.dsk", 71), ("sample400k.dsk", 10), ("dw.dc42", 33)):
        found, errors = listed(HERE.parent / name)
        check(len(found), count, name)
        check([f["name"] for f in found if "error" in f], [], f"errors in {name}")
        check(errors, "", f"errors in {name}")


PROGRAM = str(Path(sys.argv[1]).resolve())
failures = 0
for name, test in [(n, t) for n, t in globals().copy().items() if n.startswith("test_")]:
    if len(sys.argv) > 2 and name not in sys.argv[2:]:
        continue
    with tempfile.TemporaryDirectory() as folder:
        try:
            test(Path(folder))
            print(f"pass  {name}")
        except (Failed, subprocess.TimeoutExpired, json.JSONDecodeError, KeyError, IndexError) as error:
            failures += 1
            print(f"FAIL  {name}: {str(error)[:700]}")
sys.exit(1 if failures else 0)
