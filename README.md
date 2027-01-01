# Retroscope

Every disk, every app, one place.

## What is this?

A C++ command-line tool that analyzes vintage Macintosh HFS disk images and list content.

## Why?

I have thousands of disk images, containing various version of vintage (m68k) Mac Software. Findig software is difficult. Knowing if I have a specific version is difficult. Finding what software opens what type of file is difficult.

Retroscope has been created to become a tool that pull all the info from directories containing disk images in one place where it can be easily queried.

## Features

- Reads HFS and MFS disks: raw images, hard disks with a partition map, CD-ROMs, and DiskCopy images
- Opens the disk images and archives that it finds on a disk, and those inside them
- Knows the version of an application, its date, the memory that it needs, and whether it's for PowerPC
- Compares files by content: resources stored in another order are still the same application
- Only reads. Archives are unpacked in a temporary folder, deleted right after
- **Leaves nothing out silently:** what it can't read is listed at the end, on the error output

Archives (StuffIt, Compact Pro, BinHex, Zip...) need the [unar](https://theunarchiver.com/command-line)
program: `brew install unar`. Without it, they are listed as not read.

An archive that StuffIt cut in parts, to fit on floppies, is put together again. All the floppies must be in the same file,
such as a hard disk or an archive: parts in separate images on your computer are only reported.

Not read yet, but reported: HFS Plus disks, images compressed with KenCode, the formats of most installers.

## How to use?

```
$ cd src && make
$ ./retroscope apps MyDisks/
...
MPNT
    MacPaint 1.0 | MacPaint Version 1.0 | 1984-01-24 | 59 KB | 2 copies
    MacPaint 1.5 | MacPaint Version 1.5 | 1985-04-05 | 59 KB | 2 copies
    MacPaint 2.0 | MacPaint® Version 2.0. Copyright © 1985-1987 CLARIS Corporat… | 1987-12-17 | 146 KB | needs 384 KB | 2 copies
...
```

A line is one build of an application: copies with the same content are counted, not repeated.

| Command | |
|---|---|
| `apps` | The applications by creator, with their versions. `--places` shows where they are |
| `list` | Every file, with its resources. `--group` puts files of the same name together |
| `list --json` | One line of JSON for each file, with all that is known about it, for other programs |
| `diff` | The files of the last disk that aren't on the others |
| `dups` | The files that are there more than once |
| `icon` | The icons |
| `index` | Writes all that is known about a folder of disks in one file |
| `check` | Says if the applications in a new download are already in an index |
| `extract` | Makes a small disk with one application and its folder |

They all take several disks or folders, and `--type=APPL`, `--creator=MPNT` and `--name=paint` to choose files.
`--content` compares what is in the files, not only names and sizes. `--verbose` lists everything
that couldn't be read, not only a few examples.

### A collection that isn't on this computer

```
$ ./retroscope index MyDisks/                       # writes MyDisks/retroscope.index
$ ./retroscope apps --name=paint retroscope.index   # the disks aren't needed any more
$ ./retroscope check retroscope.index ~/Downloads/MacPaint.sit
MacPaint | 1.3 | new version. There: [MacPaint Version 1.0] [MacPaint Version 1.5]
```

An index can be used in place of the disks with any command but `icon` and `extract`. It has the names, versions, dates
and checksums, but not the files themselves. `list` then counts the resources of each type, without their
numbers and sizes.

Run `index` again after adding disks: only the new and changed ones are read. A disk that isn't in the folder
any more stays in the index, until `--remove-missing`. On macOS, a file that Dropbox or iCloud keeps only
online isn't read, and is reported: `--download` reads it, which downloads it. `--retry` reads again what had
something unreadable, for example after an update of retroscope.

### One application out of a large disk

```
$ ./retroscope extract --name=shufflepuck --to=Shufflepuck.dsk Games.hda
Error: this is in more than one place. Choose one with --path:
    Games:S:Shufflepuck Café 1.0 in Games.hda
    ...
$ ./retroscope extract --path="Games:S:Shufflepuck Café 1.0" --to=Shufflepuck.dsk Games.hda
```

The folder of the application becomes an HFS disk, with the same dates, icon positions and window. It is
800K or 1440K if that is enough. A Mac can open it, and copy the application from it.

- An application that isn't in a folder, but at the top of a floppy, gives a copy of this whole floppy.
- `--disk-name="MacWrite 5.0"` names the disk, for a folder that is only called "5.0".
- `--free=5m` leaves at least 5 megabytes on the disk, for an application that needs space to work. `--free=800k` is in
  kilobytes. A number without a unit is refused.
- `--alone` takes the application without the other files.
- `--path` can also be a larger folder than the application's, or the whole disk.
- The comments that "Get Info" shows aren't copied.

## Testing

`make test` in `src` makes small disks with each difficulty (files in many pieces, images inside images,
damaged disks...) and checks every byte that comes out. It needs Python 3.

sample.dsk contains a sample hfs filesystem.
sample400K.dsk contains a sample mfs filesystem.

