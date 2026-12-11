# MicroDb
A tiny database library for embedded devices

This is **NOT** a full SQL relational database system; it values compact code over features.

## Features

- Keys are `Type` (4 upper-case alphanumeric chars) + `Index` (UInt32)
    - e.g. `TAGS:1234`
- Library is **NOT** thread-safe, and should be called by only one thread at a time.
- Data is not lost with crash or power-loss at any point
- Data corruption can be detected, **might** be recoverable
- Interface only requires basic file/stream calls:
    - Open
    - Close
    - Read
    - Write
    - Length 
- Stored data is a byte array (no columns or objects), optimised for data under 60 bytes
- Library is optimised for small code size and low RAM use (a few kB)
- Cascading storage: index cache in PSRAM, store on SD Card

## Assumptions

This is designed for microcontrollers with large flash memory (such as an SPI SD card) where
writing is very slow, and reading is less slow.

It also supports PSRAM caching of index data where both reading and writing are moderately fast.

It is assumed that at least 4 files can be held open at once.
If not, the access functions must handle swapping open/close of files.

The length of individual data items is limited to 64kb, and is optimised for 59 bytes of data or less.

The database is designed for read-heavy workflows, including many reads for non-existent keys.

## Design

### Paired links

Whenever a page points to another page, `PagePtr` is used.

`PagePtr` is a _pair_ of links: `L1` and `L2`.

- If `L1` is valid, it is used
- if `L1` is invalid and `L2` is valid, `L2` is used
- if both `L1` and `L2` are **invalid**, there is no linked page.
- if both `L1` and `L2` are **valid**, the link is broken -- a logic or storage error has occurred.

Links are 32 bits.

The top 8 bits are a marker:
- `0x00` is valid: this is the value to use
- `0xC3` is stale: this is the valid value, but was about to be marked invalid
- `0xFF` is invalid: this value should not be used

Any non- `0x00`/`0xC3` value is considered invalid (to cover corruption or uninitialised data).

No link should ever have both parts marked valid. Only unused links should have both parts `0xFF`.

The bottom 24 bits are the page pointer (these point to the fixed size pages, not bytes of data).
This allows for 16'777'215 pages for each file type.
This limits files to maximum sizes:
- `IDX.MDB`: 2.6 GiB (258 MiB for full database with ideally stored b-tree)
- `FRE.MDB`: 15.8 GiB (should usually stay under 2kiB)
- `DOC.MDB`: 1 GiB

#### Updating links

| Phase            | Action     | L1 State        | L2 State        | Actual target |
|------------------|------------|-----------------|-----------------|---------------|
| No link          |            | `0xFF xxXXxxXX` | `0xFF xxXXxxXX` | None          |
| Writing 1st link | Write L1   | `0xFF 11111111` | `0xFF xxXXxxXX` | `11111111`    |
|                  | Enable L1  | `0x00 11111111` | `0xFF xxXXxxXX` | `11111111`    |
| Changing to 2nd  | Write L2   | `0x00 11111111` | `0xFF 22222222` | `11111111`    |
|                  | Stale L1   | `0xC3 11111111` | `0xFF 22222222` | `11111111`    |
|                  | Enable L2  | `0xC3 11111111` | `0x00 22222222` | `11111111`    |
|                  | Disable L1 | `0xFF 11111111` | `0x00 22222222` | `22222222`    |
| Changing to 3rd  | Write L1   | `0xFF 33333333` | `0x00 22222222` | `22222222`    |
|                  | Stale L2   | `0xFF 33333333` | `0xC3 22222222` | `22222222`    |
|                  | Enable L1  | `0x00 33333333` | `0xC3 22222222` | `33333333`    |
|                  | Disable L2 | `0x00 33333333` | `0xFF 22222222` | `33333333`    |

Then alternate between "changing to 2nd link" and "changing to 3rd link".

#### Lifecycle of data

When data is written to the database, new pages are added, links are updated, then old pages
are added to the free list.

Adding data:

1. Calculate how many pages are required
2. Check free list for an available pages
    - If found, use this page to write data
    - If not enough pages, write a new batch of pages, keep ones needed,
      and add the rest to the free list
3. Write data pages, in sequence, with links to back-pages as needed
4. Find index to data
    - If index found, update links to new end page
    - Otherwise write new link to new end page

### Files

Each database consists of a cluster of 'files'.
On SD-Card, these are real files;
In PSRAM, each file is a linked-list of large memory sectors, plus a table of file-name to first-sector.

All files are 8+3 named for compatibility with FAT filesystems.

Each `Type` has 3 files:
- `NAME_IDX.MDB`: (1016 byte pages, 63 links-per-page) Index nodes that map `Index` to a `PagePtr` in `_DOC.MDB`
- `NAME_FRE.MDB`: (1016 byte pages) List of 'free' pages in `_DOC.MDB`
- `NAME_DOC.MDB`: (  64 byte pages) Set of document pages

A valid database needs at least one page in each file, for a minimum of 2104 bytes.
A reasonable minimum size for a database is 100kb

All Files are a list of fixed size 'pages'; each file has a different layout for each page. `PagePtr` are **SInt32**. Negative page numbers are invalid, top byte should be 0x00 (Up to 16'777'215 pages possible, 1GiB upper limit for data per `Type`).

All pages in `IDX.MDB` and `DOC.MDB` end with a CRC32 checksum, which includes all bytes and headers.

Most pages are Copy-on-Write: when changing existing data,
a new page will be written with an updated version and flushed.
After the new page is in place, links will be updated to the new version:
- `DOC.MDB` changes are linked from `IDX.MDB`
- `IDX.MDB` changes are linked from the first bytes of `IDX.MDB` (and cached in memory when open)
- `FRE.MDB` changes are made in-place

Expired pages (replaced by new ones) are then placed in the `FRE.MDB` list.
When a new page is required, the free list is checked before adding any new pages.

New pages should be written in batches and added to the free list.

### IDX.MDB

Index file pages are B-Trees of `Index` numbers.

The B-tree is 6 layers deep.
The B-tree widths are 1 + 2 + 4 + 8 + 16 + 32 &rarr; totalling 63 entries per page.

Bit map:
```plain
    [6048:Data (63 entry implicit B-tree of {[32:Index], [32:L1], [32:L2]})]
    [2048:Links (32 entry links to further B-trees {[32:L1][32:L2]})]
    [32:CRC32]
```

Each item under the `32` layer has a _next_ link. If the last rank item is not a match,
follow the _next_ link (same link if search value is higher or lower than last non-match).

If an item is not found on a page, follow the apropriate link to the next page and 
search again until item is found link `L1`/`L2` are both invalid.

This should require fewer reads on larger databases, but will use more pages for index data.

### FRE.MDB

Each page is a simple list of indexes into `DOC.MDB` where the page has been deleted
or has been replaced by newer versions. Reclaiming pages should be done last-valid-page first,
and the page slot updated with `-1` value.
Bit map:
```plain
    Head: [32:L1][32:L2]
    Body: [8032:Data (Linear list of 251*{32:`PagePtr`})]
    Foot: [32:CRC32]
```

### DOC.MDB

Each page is a chunk of a document. `IDX.MDB` points to the **END** of a document,
and the page links point to earlier parts of the document. When a page is reached
where both `L1` and `L2` are invalid, this is the start of the document.

The first page of a document has no `L1` or `L2` for better space efficiency for
small documents. This is marked by having the top 3 bits of the length set.

Document pages can be partially filled, and have a data length.

First page (59 bytes data, 5 bytes meta - 92%):
```plain
    Head: [8:Length | 0xE0]
    Body: [472:Data(59 bytes)]
    Foot: [32:CRC32]
```

Following pages (51 bytes data, 13 bytes meta - 79%):
```plain
    Head: [8:Length & 0x1F]
    Body: [408:Data(51 bytes)]
    Foot: [32:L1][32:L2][32:CRC32]
```