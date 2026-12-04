# MicroDb
A tiny database library for embedded devices

This is **NOT** a full SQL relational database system; it values compact code over features.

## Features

- Keys are `Type` (4 upper-case alphanumeric chars) + `Index` (UInt32)
    - e.g. `TAGS:1234`
- Library is **NOT** thread-safe, and should be called by only one thread at a time.
- Data is not lost with crash or power-loss at any point
- Data corruption can be detected, might be recoverable
- Interface only requires basic file/stream calls:
    - Open
    - Close
    - Read
    - Write
- Stored data is a byte array (no columns or objects), optimised for data under 26 bytes
- Cascading storage: index cache in PSRAM, store on SD Card

## Assumptions

This is designed for microcontrollers with large flash memory (such as an SPI SD card) where
writing is very slow, and reading is less slow.

It also supports PSRAM caching of index data where both reading and writing are moderately fast.

It is assumed that at least 4 files can be held open at once.
If not, the access functions must handle swapping open/close of files.

The length of individual data items is limited to 64kb.

## Design

Each database consists of a cluster of 'files'.
On SD-Card, these are real files;
In PSRAM, each file is a linked-list of large memory sectors, plus a table of file-name to first-sector.

All files are 8+3 named for compatibility with FAT filesystems.

Each `Type` has 3 files:
- `NAME_IDX.UDB`: (1020 byte pages, 126 links-per-page) Index nodes that map `Index` to a `PagePtr` in `_DOC.UDB`
- `NAME_FRE.UDB`: (1020 byte pages) List of 'free' pages in `_DOC.UDB`
- `NAME_DOC.UDB`: (  32 byte pages) Set of document pages

A valid database needs at least one page in each file, for a minimum of 2072 bytes.
A reasonable minimum size for a database is 100kb

All Files are a list of fixed size (1024 byte?) 'pages'; each file has a different layout for each page. `PagePtr` are **SInt32**. Negative page numbers are invalid, top byte should be 0x00 (Up to 16'777'215 pages possible, 511MB upper limit for data per `Type`).
Links can be invalidated by writing `0xFF` to the MSB of any link.

The first bytes of any all pages in `IDX.UDB` and `DOC.UDB` contain:
- An `L1` and `L2` links to the next page as `PagePtr`s.
    - If `L1` is valid, it is used
    - if `L1` is invalid and `L2` is valid, `L2` is used
    - if both `L1` and `L2` are invalid, there is no linked page.

All pages in `IDX.UDB` and `DOC.UDB` end with a CRC32 checksum, which includes all bytes and headers.

Most pages are Copy-on-Write: when changing existing data,
a new page will be written with an updated version and flushed.
After the new page is in place, links will be updated to the new version:
- `DOC.UDB` changes are linked from `IDX.UDB`
- `IDX.UDB` changes are linked from the first bytes of `IDX.UDB` (and cached in memory when open)
- `FRE.UDB` changes are made in-place

Expired pages (replaced by new ones) are then placed in the `FRE.UDB` list.
When a new page is required, the free list is checked before adding any new pages.

New pages should be written in batches and added to the free list.

### IDX.UDB

Index file pages are B-Trees of `Index` numbers. If an `Index` is not found in one page,
continue to the next until the index is found or all pages have been tried.

Bit map:
```plain
    [32:L1][32:L2]
    [8064:Data (126 entry implicit B-tree of {32:`Index`, 32:`PagePtr`})]
    [32:CRC32]
```

The root item of each index is an implict half-way `2'147'483'647` (`0x7FffFFff`) value.
The B-tree is 6 layers deep.
The B-tree widths are 2 + 4 + 8 + 16 + 32 + 64 &rarr; totalling 126 entries (21× strides).

##### Notes
If we hit speed issues, we can switch the last layer to a set of `L1`/`L2` links.
We could also add 1/4 and 3/4 implicit values to layer 2 to improve balance?

### FRE.UDB

Each page is a simple list of indexes into `DOC.UDB` where the page has been deleted
or has been replaced by newer versions. Reclaiming pages should be done last-valid-page first,
and the page slot updated with `-1` value.
Bit map:
```plain
    Head: [32:L1][32:L2]
    Body: [8064:Data (Linear list of 252*{32:`PagePtr`})]
    Foot: [32:CRC32]
```

### DOC.UDB

Each page is a chunk of a document. `IDX.UDB` points to the **END** of a document,
and the page links point to earlier parts of the document. When a page is reached
where both `L1` and `L2` are invalid, this is the start of the document.

The first page of a document has no `L1` or `L2` for better space efficiency for
small documents. This is marked by having the top 3 bits of the length set.

Document pages can be partially filled, and have a data length.

First page (27 bytes data, 5 bytes meta):
```plain
    Head: [8:Length | 0xE0]
    Body: [208:Data(27 bytes)]
    Foot: [32:CRC32]
```

Following pages (19 bytes data, 13 bytes meta):
```plain
    Head: [8:Length & 0x1F]
    Body: [152:Data(19 bytes)]
    Foot: [32:L1][32:L2][32:CRC32]
```