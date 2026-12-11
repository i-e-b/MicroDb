#include "library.h"

#include <cstdlib>

#include "mdb_util.h"

/** Shorthand for <c>const auto</c> */
#define let const auto

#define int static_assert(false, "Use better integer types")
#define long static_assert(false, "Use better integer types")

#pragma region "Flags and masks"

constexpr uint32_t PageZero          = 0x00000000; //!< Marker for page zero. Should always be valid
constexpr uint32_t InvalidLinkMarker = 0xFF000000; //!< Marker for invalid links
constexpr uint32_t StaleLinkMarker   = 0xC3000000; //!< Marker for invalid links
constexpr uint32_t LinkPointerMask   = 0x00FFffFF; //!< Mask for link pointer (16 million page limit)

constexpr uint8_t FirstPageMarker = 0xC0; //!< Marker for first page in document (top 2 bits, for <c>mdbDataFirstPage_t</c>)
constexpr uint8_t PageLengthMask  = 0x3F; //!< Mask for length of data in page (0..63)

constexpr uint32_t HalfKey = 0x7FffFFff; //!< Half the range of keys (implicit first item in first index page)

#pragma endregion "Flags and masks"

#pragma region "Type layouts"

// ReSharper disable CppUseInternalLinkage

typedef uint32_t PagePointer_t;
typedef uint32_t Crc32_t;

/** Storage configuration object (for cache and storage) */
typedef struct mdbConfig_t {
    size_t sizeLimit; //!< maximum size for all data. This can be zero for cache.
    mdb_OpenFile_t open; //!< function to create/open a file
    mdb_CloseFile_t close; //!< function to close files
    mdb_FileSize_t size;
    mdb_Read_t read; //!< function to read data
    mdb_Write_t write; //!< function to write data
} mdbConfig_t;

/** Active session object */
typedef struct mdbSession_t {
    char typeName[4]; //!< Name of type being stored

    bool cacheIsComplete; //!< if <c>true</c>, all keys are represented in cache, and we don't need to go to store if a key is not found

    mdbConfig_t* cache; //!< [Optional] cache configuration
    mdbConfig_t* store; //!< Storage configuration

    void* cacheFile; //!< open cache file, or <c>nullptr</c> if not open
    void* indexFile; //!< open storage index file, or <c>nullptr</c> if not open
    void* freeFile; //!< open storage free-list file, or <c>nullptr</c> if not open
    void* dataFile; //!< open storage data file, or <c>nullptr</c> if not open

    // cache of last key/data-page written to speed up appending
    //uint32_t lastKey;
    //PagePointer_t lastKeyDataPage;
} mdbSession_t;

/** A pair of page links (used to support crash-resistant changes) */
typedef struct mdbLinkPair_t {
    PagePointer_t L1; //!< First link (used if valid)
    PagePointer_t L2; //!< Second list (used if valid AND L1 is not valid)
} mdbLinkPair_t;

/** Entry from index B-tree */
typedef struct mdbBTreeEntry_t {
    uint32_t Key; //!< Key value
    mdbLinkPair_t Links; //!< Page pointer into data file. If this is invalid, the entry is empty.
} mdbBTreeEntry_t;

/** Structure of an index page */
typedef struct mdbIndexPage_t {
    static constexpr int32_t DataSize = 63;
    static constexpr int32_t LinkSize = 32;

    mdbBTreeEntry_t Data[DataSize]; //!< B-tree entries
    mdbLinkPair_t Links[LinkSize]; //!< Link entries
    Crc32_t CRC32; //!< checksum of entire page
} mdbIndexPage_t;

/** Structure of an free-list page */
typedef struct mdbFreePage_t {
    static constexpr int32_t SlotCount = 251;

    mdbLinkPair_t NextFreePage; //!< Links to next free page
    PagePointer_t Pages[SlotCount]; //!< List of free pages
    Crc32_t CRC32; //!< checksum of entire page
} mdbFreePage_t;

/** Structure for the first page in a document.
 * This will be the structure for a one-page document,
 * and the last page in a chain.
 */
typedef struct mdbDataFirstPage_t {
    static constexpr int32_t BodyBytes = 59;

    uint8_t LengthHeader; //!< Length of data ON THIS PAGE; <b>MUST</b> have <c>FirstPageMarker</c>
    uint8_t Body[BodyBytes]; //!< Data stored in page
    Crc32_t CRC32; //!< checksum of entire page
} mdbDataFirstPage_t;

/** Structure for the link pages in a multi-page document */
typedef struct mdbDataLinkPage_t {
    static constexpr int32_t BodyBytes = 51;

    uint8_t LengthHeader; //!< Length of data ON THIS PAGE, WITHOUT <c>FirstPageMarker</c>, masked with <c>PageLengthMask</c>
    uint8_t Body[BodyBytes]; //!< Data stored in page
    mdbLinkPair_t PreviousData; //!< Link to 'next' page, which is data earlier in the document
    Crc32_t CRC32; //!< checksum of entire page
} mdbDataLinkPage_t;

// ReSharper restore CppUseInternalLinkage

constexpr size_t MinimumStorageSize = sizeof(mdbIndexPage_t) + sizeof(mdbFreePage_t) + sizeof(mdbDataLinkPage_t); // One page in each file

#pragma endregion "Type layouts"

#pragma region "Setup and tear-down"

/** Create a storage/cache configuration for MicroDb.
 * This can be used for multiple sessions and type names.
 *
 * @param sizeLimit maximum size for all data. This can be zero for cache.
 * @param open function to create/open a file
 * @param close function to close files
 * @param size function to read current file size
 * @param read function to read data
 * @param write function to write data
 *
 * @returns pointer to configuration object, or <c>nullptr</c> if configuration failed.
 */
mdbConfig_t* mdb_configure(
    const size_t sizeLimit,
    const mdb_OpenFile_t open, const mdb_CloseFile_t close,
    const mdb_FileSize_t size,
    const mdb_Read_t read, const mdb_Write_t write
) {
    if (sizeLimit < MinimumStorageSize) {
        mLOG("Invalid size. Expected at least %lld, got %lld.", MinimumStorageSize, sizeLimit)
        return nullptr;
    }

    if (null(open) || null(close) || null(read) || null(write)) {
        mLOG("Configuration must supply all file functions")
        return nullptr;
    }

    let result = NEW(mdbConfig_t);
    if (null(result)) {
        mLOG("Failed to allocate memory")
        return nullptr;
    }

    result->sizeLimit = sizeLimit;
    result->open = open;
    result->close = close;
    result->read = read;
    result->write = write;
    result->size = size;

    return result;
}

/** Release configuration object */
void mdb_freeConfig(mdbConfig_t** config) {
    FREE(config)
}


constexpr int32_t CaseSwitch = 'a' - 'A';

static bool normaliseName(const char* type_name, char str[4]) {
    for (uint8_t i = 0; i < 4; ++i) {
        let c = type_name[i];
        if (c < '0' || c > 'z') return false;
        if (c > 'Z' && c < 'a') return false;

        str[i] = (c > 'Z') ? static_cast<char>(c - CaseSwitch) : c;
    }
    return true;
}

/** Try to open a database session, creating the database if required
 * @param typeName type name to be stored. Case insensitive alpha-numeric 4 character code. Must not contain spaces.
 * @param cache [Optional] cache storage configuration as created by <c>mdb_configure()</c>
 * @param store [Required] permanent storage configuration as created by <c>mdb_configure()</c>
 * @returns pointer to session object, or <c>nullptr</c> on failure.
 */
mdbSession_t* mdb_createOrOpen(const char typeName[4], mdbConfig_t* cache, mdbConfig_t* store) {
    if (null(store)) return nullptr;

    auto result = NEW(mdbSession_t);

    if (null(result)) return nullptr;
    if (!normaliseName(typeName, result->typeName)) {
        mLOG("Invalid type name '%s'. Must be 4 characters in the range '0'..'9', 'A'..'Z'.", typeName)
        FREE(&result)
        return nullptr;
    }

    result->cache     = cache;
    result->store     = store;

    result->cacheFile = nullptr;
    result->cacheIsComplete = false;

    result->indexFile = nullptr;
    result->freeFile  = nullptr;
    result->dataFile  = nullptr;

    return result;
}

/** Release a session as created by <c>mdb_createOrOpen()</c> */
void mdb_freeSession(mdbSession_t** session) {
    // Ensure files are closed
    if (null(session) || null(*session)) return;

    let tmp = *session;

    let cache = tmp->cache;
    if (!null(cache) && !null(tmp->cacheFile)) cache->close(&(tmp->cacheFile));

    let store = tmp->store;
    if (!null(store)) {
        if (!null(tmp->indexFile)) store->close(&(tmp->indexFile));
        if (!null(tmp->freeFile)) store->close(&(tmp->freeFile));
        if (!null(tmp->dataFile)) store->close(&(tmp->dataFile));
    }

    // Free the session object
    FREE(session)
}

#pragma endregion "Setup and tear-down"

#pragma region "CRC32"
constexpr uint32_t crcPolynomial = 0xedb88320UL; //!< CRC32 base polynomial. MUST NOT be changed
constexpr uint32_t crcSeed       = 0xffFFffFFUL; //!< CRC32 seed value. MUST NOT be changed

static bool crcTableGenerated = false; //!< set to true once we've generated the acceleration table
static uint32_t crcTable[256]; //!< acceleration table for CRC32 calculation.
// Note: you can avoid using this 1kiB table, but the calculation is a LOT slower. See https://gist.github.com/i-e-b/190b0462223cb8fb404808bad78e20e5

static void crc32GenerateTable() {
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t entry = i;
        for (uint8_t j = 0; j < 8; ++j) {
            entry = ((entry & 1) == 1) ? ((entry >> 1) ^ crcPolynomial) : (entry >> 1);
        }
        crcTable[i] = entry;
    }
    crcTableGenerated = true;
}

/**
 * Return an initial seed value for a crc32 check
 */
static uint32_t crc32_start() {
    if (!crcTableGenerated) crc32GenerateTable();
    return crcSeed;
}

/**
 * Update a crc32 value with a data byte
 * @param crc crc32 value which will be updated in place
 * @param byte next data byte
 */
static void crc32_feed(uint32_t* crc, uint8_t byte) {
    uint32_t c = *crc;
    c          = (c >> 8) ^ crcTable[(byte ^ c) & 0xff];
    *crc       = c;
}

/**
 * Complete a CRC32 checksum, returning the final value
 * @param crc CRC32 value as updated with crc32_feed
 * @returns final checksum value. Never returns zero
 */
static uint32_t crc32_finish(const uint32_t* crc) {
    const uint32_t result = ~(*crc);
    return result == 0 ? 1 : result;
}

#pragma endregion "CRC32"

#pragma region "Internal functions"

/** Self-reversing scatter function to decorrelate sequential integers */
static uint32_t scramble(uint32_t v) {
    v ^= 0x1ca7bc5b;
    v *= 0x1ca7bc5b;
    v &= 0xffffffff;

    v = ((v >> 1) & 0x55555555) | ((v & 0x55555555) << 1);
    v = ((v >> 2) & 0x33333333) | ((v & 0x33333333) << 2);
    v = ((v >> 4) & 0x0f0f0f0f) | ((v & 0x0f0f0f0f) << 4);
    v = ((v >> 8) & 0x00ff00ff) | ((v & 0x00ff00ff) << 8);
    v = (v >> 16) | (v << 16);
    v &= 0xffffffff;

    v *= 0x6b5f13d3;
    v &= 0xffffffff;
    v ^= 0x1ca7bc5b;
    return v;
}

/** Check a link pair to see if it can be followed.
 * @param link link pair to inspect
 * @param pagePtr [Optional] if the link can be followed, the page pointer is written here
 * @returns <c>true</c> if of of the links is valid, <c>false</c> if both are invalid.
 */
static bool tryFollowLink(const mdbLinkPair_t* link, PagePointer_t* pagePtr) {
    if (!null(pagePtr)) *pagePtr = InvalidLinkMarker;
    if (null(link)) return false;

    let active1 = (link->L1 & InvalidLinkMarker) == 0;
    let active2 = (link->L2 & InvalidLinkMarker) == 0;

    let stale1 = (link->L1 & InvalidLinkMarker) == StaleLinkMarker;
    let stale2 = (link->L2 & InvalidLinkMarker) == StaleLinkMarker;

    // Unfollowable states
    if (!active1 && !active2) return false; // Invalid link (no target)
    if ((active1 && active2) || (stale1 && stale2)) { // Broken link (2 targets)
        mLOG("Broken links: both links in same state (L1=%x, L2=%x)", link->L1, link->L2)
        return false;
    }

    // Normal states
    if (active1) {
        if (!null(pagePtr)) *pagePtr = link->L1;
        return true;
    }
    if (active2) {
        if (!null(pagePtr)) *pagePtr = link->L2;
        return true;
    }

    // Crash recovery states
    if (stale1) { // Use 2
        mLOG("DB crash during link switch L1->L2")
        if (!null(pagePtr)) *pagePtr = link->L2;
        return true;
    }
    if (stale2) { // Use 1
        mLOG("DB crash during link switch L2->L1")
        if (!null(pagePtr)) *pagePtr = link->L1;
        return true;
    }

    // Should never happen
    mLOG("Broken links: Unexpected link states (L1=%x, L2=%x)", link->L1, link->L2)
    return false;
}

/** Calculate how many data pages are required for a data size.
 * This will give a count of 1 if data size is zero.
 * @param fromStart if <c>true</c>, include a first page (larger)
 * @param dataSize number of bytes to store
 * @returns number of pages required
 */
static int32_t calculateDataPages(const bool fromStart, const int32_t dataSize) {
    int32_t remains = dataSize;

    if (fromStart) {
        if (dataSize <= mdbDataFirstPage_t::BodyBytes) return 1;
        remains -= mdbDataFirstPage_t::BodyBytes;
    }

    let fullPages = remains / mdbDataLinkPage_t::BodyBytes;
    let totalFull = fullPages * mdbDataLinkPage_t::BodyBytes;
    let partial = remains - totalFull;

    if (partial > 0) return fullPages + 2;
    return fullPages + 1;
}

/** Return <c>true</c> if the pointer is marked as valid */
static bool isValidPointer(const uint32_t ptr) {
    return (ptr & InvalidLinkMarker) == 0;
}

/** Calculate CRC32 of data, not including last 4 bytes */
static uint32_t rawCrc32(void* data, const size_t length) {
    auto crc = crc32_start();
    auto raw = static_cast<uint8_t*>(data);
    let end = length - sizeof(Crc32_t);

    for (size_t i = 0; i < end; ++i) {
        crc32_feed(&crc, *(raw++));
    }
    return crc32_finish(&crc);
}

/** Check data CRC32 */
static bool isIndexPageValid(mdbIndexPage_t* page) {
    let expected = rawCrc32(page, sizeof(mdbIndexPage_t));
    return page->CRC32 == expected;
}

/** Check data CRC32 */
static bool isFreePageValid(mdbFreePage_t* page) {
    let expected = rawCrc32(page, sizeof(mdbFreePage_t));
    return page->CRC32 == expected;
}

static bool isFirstDataPage(void* page) {
    if (null(page)) return false;

    let bytes = static_cast<uint8_t*>(page);
    return (bytes[0] & FirstPageMarker) == FirstPageMarker;
}

/** Check data CRC32 */
static bool isDataLinkPageValid(mdbDataLinkPage_t* page) {
    let expected = rawCrc32(page, sizeof(mdbDataLinkPage_t));
    return page->CRC32 == expected;
}
/** Check data CRC32 */
static bool isDataFirstPageValid(mdbDataFirstPage_t* page) {
    let expected = rawCrc32(page, sizeof(mdbDataFirstPage_t));
    return page->CRC32 == expected;
}

/** Update the CRC32 value for an index page */
static void setIndexPageCrc32(mdbIndexPage_t* page) {
    page->CRC32 = rawCrc32(page, sizeof(mdbIndexPage_t));
}
/** Update the CRC32 value for a free list page */
static void setFreePageCrc32(mdbFreePage_t* page) {
    page->CRC32 = rawCrc32(page, sizeof(mdbFreePage_t));
}
/** Update the CRC32 value for an index page */
static void setDataFirstPageCrc32(mdbDataFirstPage_t* page) {
    page->CRC32 = rawCrc32(page, sizeof(mdbDataFirstPage_t));
}
/** Update the CRC32 value for an index page */
static void setDataLinkPageCrc32(mdbDataLinkPage_t* page) {
    page->CRC32 = rawCrc32(page, sizeof(mdbDataLinkPage_t));
}

/** Expand a file to place a new page at the end. This will also correct the alignment of the file if required
 * @param session an active database session
 * @param file file to extend
 * @param pageSize size and alignment of pages in this file
 * @param pageIndex on return, this will contain the new page pointer
 * @returns <c>true</c> on success, <c>false</c> on error
 */
static bool tryAppendAlignedPage(const mdbSession_t* session, void* file, const int32_t pageSize, PagePointer_t* pageIndex) {
    if (!null(pageIndex)) *pageIndex = InvalidLinkMarker;
    if (null(session) || null(file) || pageSize < 1 || pageSize > 100 KILOBYTES) return false;

    // Find last data page
    let existingSize      = session->store->size(file);
    let existingPageCount = existingSize / pageSize;
    auto startPageByte = existingPageCount * pageSize;

    // Write block for any missing bytes to alignment
    if (existingSize > startPageByte) {
        // File alignment is wrong. Add more data to align
        startPageByte += pageSize;
        let missingBytes = startPageByte - existingSize;
        if (missingBytes > pageSize) {
            mLOG("Alignment math is wrong!")
            return false;
        }

        auto buffer = ALLOC(uint8_t, missingBytes);
        let actual = session->store->write(file, existingSize, buffer, missingBytes);
        FREE(&buffer);

        if (actual != missingBytes) {
            mLOG("Alignment failed!")
            return false;
        }
        mLOG("Fixed file alignment")
    }

    // Write the new blank page
    auto buffer = ALLOC(uint8_t, pageSize);
    let actual = session->store->write(file, startPageByte, buffer, pageSize);
    FREE(&buffer);
    if (actual != pageSize) {
        mLOG("Writing blank page failed")
        return false;
    }

    if (!null(pageIndex)) *pageIndex = startPageByte / pageSize;
    return true;
}

/** Read index page from storage. Checks size and CRC32.
 * @param session active database session
 * @param page allocated page to copy into
 * @param position page position to read from
 * @returns <c>true</c> on success, <c>false</c> on any kind of failure
 */
static bool tryReadIndexPage(const mdbSession_t* session, mdbIndexPage_t* page, const PagePointer_t position) {
    if (null(session) || null(session->indexFile)) return false;

    constexpr auto pageSize = sizeof(mdbIndexPage_t);
    let offset = position * pageSize;
    let read = session->store->read(session->indexFile, offset, reinterpret_cast<uint8_t *>(page), pageSize);
    if (read < pageSize) {
        mLOG("Index file was truncated at %llx.", offset)
        return false;
    }

    // Error if page is corrupt
    if (!isIndexPageValid(page)) {
        mLOG("Found bad CRC32 in index page at position %llx.", offset)
        // NOTE: we still return true
    }

    return true;
}

/** Read free-list page from storage. Checks size and CRC32.
 * @param session active database session
 * @param page allocated page to copy into
 * @param position page position to read from
 * @returns <c>true</c> on success, <c>false</c> on any kind of failure
 */
static bool tryReadFreePage(const mdbSession_t* session, mdbFreePage_t* page, const PagePointer_t position) {
    if (null(session) || null(session->freeFile)) return false;

    constexpr auto pageSize = sizeof(mdbFreePage_t);
    let offset = position * pageSize;
    let read = session->store->read(session->freeFile, offset, reinterpret_cast<uint8_t *>(page), pageSize);
    if (read < pageSize) {
        mLOG("Free file was truncated at %llx.", offset)
        return false;
    }

    // Error if page is corrupt
    if (!isFreePageValid(page)) {
        mLOG("Found bad CRC32 in free-list page at position %llx.", offset)
        // NOTE: we still return true
    }

    return true;
}

/** Read data link page from storage. Checks size and CRC32.
 * @param session active database session
 * @param page allocated page to copy into
 * @param position page position to read from
 * @returns <c>true</c> on success, <c>false</c> on any kind of failure
 */
static bool tryReadDataLinkPage(const mdbSession_t* session, mdbDataLinkPage_t* page, const PagePointer_t position) {
    if (null(session) || null(session->dataFile)) return false;

    constexpr auto pageSize = sizeof(mdbDataLinkPage_t);
    let offset = position * pageSize;
    let read = session->store->read(session->dataFile, offset, reinterpret_cast<uint8_t *>(page), pageSize);
    if (read < pageSize) {
        mLOG("Data file was truncated at %llx.", offset)
        return false;
    }

    // Error if page is corrupt
    if (!isDataLinkPageValid(page)) {
        mLOG("Found bad CRC32 in data page at position %llx.", offset)
        // NOTE: we still return true
    }

    return true;
}

/** Read data first page from storage. Checks size and CRC32.
 * @param session active database session
 * @param page allocated page to copy into
 * @param position page position to read from
 * @returns <c>true</c> on success, <c>false</c> on any kind of failure
 */
static bool tryReadDataFirstPage(const mdbSession_t* session, mdbDataFirstPage_t* page, const PagePointer_t position) {
    if (null(session) || null(session->dataFile)) return false;

    constexpr auto pageSize = sizeof(mdbDataFirstPage_t);
    let offset = position * pageSize;
    let read = session->store->read(session->dataFile, offset, reinterpret_cast<uint8_t *>(page), pageSize);
    if (read < pageSize) {
        mLOG("Data file was truncated at %llx.", offset)
        return false;
    }

    // Error if page is corrupt
    if (!isDataFirstPageValid(page)) {
        mLOG("Found bad CRC32 in data page at position %llx.", offset)
        // NOTE: we still return true
    }

    return true;
}

/** Write index page. Updates CRC32 and checks size
 * @param session active database session
 * @param page data to write to file
 * @param position page position in file
 * @returns <c>true</c> on success, <c>false</c> on any error
 */
static bool tryWriteIndexPage(const mdbSession_t* session, mdbIndexPage_t* page, const PagePointer_t position) {
    if (null(session) || null(session->indexFile)) return false;

    constexpr auto pageSize = sizeof(mdbIndexPage_t);
    setIndexPageCrc32(page);
    let offset = position * pageSize;
    let wrote = session->store->write(session->indexFile, offset, reinterpret_cast<uint8_t *>(page), pageSize);
    if (wrote < pageSize) {
        mLOG("Failed to write to index file")
        return false;
    }
    return true;
}

/** Write free-list page. Updates CRC32 and checks size
 * @param session active database session
 * @param page data to write to file
 * @param position page position in file
 * @returns <c>true</c> on success, <c>false</c> on any error
 */
static bool tryWriteFreePage(const mdbSession_t* session, mdbFreePage_t* page, const PagePointer_t position) {
    if (null(session) || null(session->freeFile)) return false;

    constexpr auto pageSize = sizeof(mdbFreePage_t);
    setFreePageCrc32(page);
    let offset = position * pageSize;
    let wrote = session->store->write(session->freeFile, offset, reinterpret_cast<uint8_t *>(page), pageSize);
    if (wrote < pageSize) {
        mLOG("Failed to write to free file")
        return false;
    }
    return true;
}

/** Write data page. Updates CRC32 and checks size
 * @param session active database session
 * @param page data to write to file
 * @param position page position in file
 * @returns <c>true</c> on success, <c>false</c> on any error
 */
static bool tryWriteDataLinkPage(const mdbSession_t* session, mdbDataLinkPage_t* page, const PagePointer_t position) {
    if (null(session) || null(session->dataFile)) return false;

    constexpr auto pageSize = sizeof(mdbDataLinkPage_t);
    setDataLinkPageCrc32(page);
    let offset = position * pageSize;
    let wrote = session->store->write(session->dataFile, offset, reinterpret_cast<uint8_t *>(page), pageSize);
    if (wrote < pageSize) {
        mLOG("Failed to write to data file")
        return false;
    }
    return true;
}

/** Write data page. Updates CRC32 and checks size
 * @param session active database session
 * @param page data to write to file
 * @param position page position in file
 * @returns <c>true</c> on success, <c>false</c> on any error
 */
static bool tryWriteDataFirstPage(const mdbSession_t* session, mdbDataFirstPage_t* page, const PagePointer_t position) {
    if (null(session) || null(session->dataFile)) return false;

    constexpr auto pageSize = sizeof(mdbDataFirstPage_t);
    setDataFirstPageCrc32(page);
    let offset = position * pageSize;
    let wrote = session->store->write(session->dataFile, offset, reinterpret_cast<uint8_t *>(page), pageSize);
    if (wrote < pageSize) {
        mLOG("Failed to write to data file")
        return false;
    }
    return true;
}

/** Update a link pair in-place with minimal data read & written.
 * This goes through the process described in <c>README.md#updating-links</c>
 * <p>You <b>MUST</b> update the containing page's CRC32 after changes are made</p>
 * Note: use <c>offsetof(type, member)</c> to get the offset
 * @param session active database session
 * @param file file to update
 * @param pageToChange page to update (must be a valid link)
 * @param pageSize size of pages in this file
 * @param offset offset into page of a <c>mdbLinkPair_t</c> structure
 * @param newLink new value for the link (this is allowed to be invalid)
 * @returns <c>true</c> on success.
 */
static bool tryUpdateLinkPair(const mdbSession_t* session, void* file,
    const PagePointer_t pageToChange, const int32_t pageSize, const int32_t offset,
    const PagePointer_t newLink)
{
    if (null(session) || null(file) || offset < 0 || offset > 10 KILOBYTES) return false;
    if (!isValidPointer(pageToChange) || pageSize < 1 || pageSize > 10 KILOBYTES) return false;

    constexpr auto blockSize = sizeof(mdbLinkPair_t);

    let position = (pageToChange * pageSize) + offset;

    mdbLinkPair_t link = {};

    let read = session->store->read(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
    if (read != blockSize) {
        mLOG("Failed to read original link")
        return false;
    }

    if (!isValidPointer(newLink)) {
        // We want to break the link. Write invalid marker on both, then we're done
        link.L1 |= InvalidLinkMarker;
        link.L2 |= InvalidLinkMarker;
        let wrote = session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        return wrote == blockSize;
    }

    // If we get here, we want to write a valid link.
    // Determine what state we're in
    let active1 = (link.L1 & InvalidLinkMarker) == 0;
    let active2 = (link.L2 & InvalidLinkMarker) == 0;

    let stale1 = (link.L1 & InvalidLinkMarker) == StaleLinkMarker;
    let stale2 = (link.L2 & InvalidLinkMarker) == StaleLinkMarker;

    // Normal states
    if (active1) { // L1 is active, switch to L2
        // Write L2
        link.L2 = newLink | InvalidLinkMarker;
        auto total = session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        // Stale L1
        link.L1 |= StaleLinkMarker;
        total += session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        // Enable L2
        link.L2 = newLink;
        total += session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        // Disable L1
        link.L1 |= InvalidLinkMarker;
        total += session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        return (blockSize * 4) == total;
    }
    if (active2) { // L2 is active, switch to L1 (3rd)
        // Write L1
        link.L1 = newLink | InvalidLinkMarker;
        auto total = session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        // Stale L2
        link.L2 |= StaleLinkMarker;
        total += session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        // Enable L1
        link.L1 = newLink;
        total += session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        // Disable L2
        link.L2 |= InvalidLinkMarker;
        total += session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        return (blockSize * 4) == total;
    }

    // Crash recovery states
    if (stale1) { // L1 is 'stale', we were part-way through setting L2 link. Move back to L1:
        mLOG("DB crash during link switch L1->L2")
        // Write L1
        link.L1 = newLink | InvalidLinkMarker;
        auto total = session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        // Enable L1
        link.L1 = newLink;
        total += session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        // Disable L2
        link.L2 |= InvalidLinkMarker;
        total += session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        return (blockSize * 4) == total;
    }
    if (stale2) { // L2 is 'stale', we were part-way through setting L1 link. Move to L2:
        mLOG("DB crash during link switch L2->L1")
        // Write L2
        link.L2 = newLink | InvalidLinkMarker;
        auto total = session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        // Stale L1
        link.L1 |= StaleLinkMarker;
        total += session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        // Enable L2
        link.L2 = newLink;
        total += session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        // Disable L1
        link.L1 |= InvalidLinkMarker;
        total += session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        return (blockSize * 4) == total;
    }

    // Invalid or empty link
    {
        // Write L1
        link.L1 = newLink | InvalidLinkMarker;
        link.L2 = InvalidLinkMarker;
        auto total = session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        // Enable L1
        link.L1 = newLink;
        total += session->store->write(file, position, reinterpret_cast<uint8_t*>(&link), blockSize);
        return (blockSize * 2) == total;
    }
}

/** Update the data-page link of an index page with minimal data read & written.
 * <p>CRC32 checksum is only updated at the end of the process</p>
 * @param session an active database session
 * @param indexPagePtr the index page to update
 * @param indexSlot the slot to write into
 * @param key
 * @param dataPagePtr
 * @returns <c>true</c> on success
 */
static bool tryUpdateIndexEntry(const mdbSession_t* session, const PagePointer_t indexPagePtr, const int32_t indexSlot, const uint32_t key, const PagePointer_t dataPagePtr) {
    // Calculate node positions
    constexpr auto nodeSize = sizeof(mdbBTreeEntry_t);
    constexpr auto pageSize = sizeof(mdbIndexPage_t);
    let nodePosition = (indexPagePtr * pageSize) + offsetof(mdbIndexPage_t, Data) + (nodeSize * indexSlot);
    let linkPosition = offsetof(mdbIndexPage_t, Data) + (nodeSize * indexSlot) + offsetof(mdbBTreeEntry_t, Links);

    // Read the existing node
    mdbBTreeEntry_t treeNode = {};
    let read = session->store->read(session->indexFile, nodePosition, reinterpret_cast<uint8_t*>(&treeNode), nodeSize);
    if (read != nodeSize) {
        mLOG("Failed to read index node")
        return false;
    }

    // If we are changing the key, invalidate data links then update key
    if (treeNode.Key != key) {
        if (!tryUpdateLinkPair(session, session->indexFile, indexPagePtr, pageSize, static_cast<int32_t>(linkPosition), InvalidLinkMarker)) {
            mLOG("Failed to reset links")
            return false;
        }

        treeNode.Key = key;
        treeNode.Links.L1 = InvalidLinkMarker;
        treeNode.Links.L2 = InvalidLinkMarker;
        let wrote = session->store->write(session->indexFile, nodePosition, reinterpret_cast<uint8_t*>(&treeNode), nodeSize);
        if (wrote != nodeSize) {
            mLOG("Failed to update key")
            return false;
        }
    }

    // Update the links
    if (!tryUpdateLinkPair(session, session->indexFile, indexPagePtr, pageSize, static_cast<int32_t>(linkPosition), dataPagePtr)) {
        mLOG("Failed to update links to document")
        return false;
    }

    // Fix the CRC32
    bool ok = false;
    auto fullPage = NEW(mdbIndexPage_t);

    if (tryReadIndexPage(session, fullPage, indexPagePtr)) {
        ok = tryWriteIndexPage(session, fullPage, indexPagePtr);
    }
    if (!ok) {
        mLOG("Failed to update CRC32 on index page")
    }

    FREE(&fullPage)

    return ok;
}

/** Try to open the cache file if not already open.
 * If the cache needs to be opened, it will load from storage.
 * @returns <c>true</c> if the cache is available on return. <c>false</c> if cache cannot be used.
 */
static bool tryWakeCache(const mdbSession_t* session) {
    if (null(session)) return false;

    // Already up
    if (!null(session->cacheFile)) return true;

    // TODO: create file and load from store:
    if (null(session->cache)) return false;

    mLOG("Cache loading is not yet implemented")
    return false;
}

/** Try to open the storage index file if not already open.
 * @returns <c>true</c> if the file is available on return. <c>false</c> on error
 */
static bool tryWakeIndex(mdbSession_t* session) {
    if (null(session)) return false;

    // Already up
    if (!null(session->indexFile)) return true;

    if (null(session->store)) return false; // invalid

    // Configure file name
    let tn = session->typeName;
    char name[13] = "XXXX_IDX.MDB";
    name[0] = tn[0];
    name[1] = tn[1];
    name[2] = tn[2];
    name[3] = tn[3];

    // Try to open the file
    session->indexFile = session->store->open(name);
    if (null(session->indexFile)) {
        mLOG("Failed to open file '%s'", name)
        return false;
    }
    mLOG("Opened file '%s'", name)

    // Test if first page is in place: at least one of the first two links should have the invalid mark
    uint8_t links[8] = {};
    let read = session->store->read(session->indexFile, 0, links, 8);

    if (read < 8 || (links[0] != 0xFF && links[4] != 0xFF)) {
        mLOG("File '%s' is empty, will fill with empty index page", name)

        auto page = NEW(mdbIndexPage_t);
        if (null(page)) {
            mLOG("Failed to create new index page")
            return false;
        }

        for (auto & [Key, Link] : page->Data) {
            Key = 0;
            Link.L1 = InvalidLinkMarker;
            Link.L2 = InvalidLinkMarker;
        }
        for (auto & [L1, L2] : page->Links) {
            L1 = InvalidLinkMarker;
            L2 = InvalidLinkMarker;
        }

        let ok = tryWriteIndexPage(session, page, 0);

        FREE(&page)

        if (!ok) {
            mLOG("Failed to write new index page")
            return false;
        }
        mLOG("File '%s' written with root index page", name)
    }

    return true;
}

/** Try to open the storage free list file if not already open.
 * @returns <c>true</c> if the file is available on return. <c>false</c> on error
 */
static bool tryWakeFreeList(mdbSession_t* session) {
    if (null(session)) return false;

    // Already up
    if (!null(session->freeFile)) return true;

    if (null(session->store)) return false; // invalid

    // Configure file name
    let tn = session->typeName;
    char name[13] = "XXXX_FRE.MDB";
    name[0] = tn[0];
    name[1] = tn[1];
    name[2] = tn[2];
    name[3] = tn[3];

    // Try to open the file
    session->freeFile = session->store->open(name);
    if (null(session->freeFile)) {
        mLOG("Failed to open file '%s'", name)
        return false;
    }
    mLOG("Opened file '%s'", name)

    // Test if first page is in place: at least one of the first two links should have the invalid mark
    uint8_t links[8] = {};
    let read = session->store->read(session->freeFile, 0, links, 8);

    if (read < 8 || (links[0] != 0xFF && links[4] != 0xFF)) {
        mLOG("File '%s' is empty, will fill with empty free page", name)
        auto page = NEW(mdbFreePage_t);
        if (null(page)) {
            mLOG("Failed to create new free page")
            return false;
        }
        page->NextFreePage.L1 = InvalidLinkMarker;
        page->NextFreePage.L2 = InvalidLinkMarker;

        for (auto &ptr : page->Pages) {
            ptr = InvalidLinkMarker;
        }
        setFreePageCrc32(page);

        let ok = tryWriteFreePage(session, page, 0);

        FREE(&page)

        if (!ok) {
            mLOG("Failed to write new free page")
            return false;
        }
        mLOG("File '%s' written with root free page", name)
    }

    return true;
}

/** Try to open the storage data file if not already open.
 * @returns <c>true</c> if the file is available on return. <c>false</c> on error
 */
static bool tryWakeDataFile(mdbSession_t* session) {
    if (null(session)) return false;

    // Already up
    if (!null(session->dataFile)) return true;

    if (null(session->store)) return false; // invalid

    // Configure file name
    let tn = session->typeName;
    char name[13] = "XXXX_DOC.MDB";
    name[0] = tn[0];
    name[1] = tn[1];
    name[2] = tn[2];
    name[3] = tn[3];

    // Try to open the file
    session->dataFile = session->store->open(name);
    if (null(session->dataFile)) {
        mLOG("Failed to open file '%s'", name)
        return false;
    }
    mLOG("Opened file '%s'", name)

    return true;
}

/** Add a new index page to the index file, linked to a previous index page
 * @param session an active database session
 * @param indexPage on input, the last page found during search. On output, the new page
 * @param followSlot the last follow slot at end of search (0..31)
 * @returns <c>true</c> if new page is written correctly, <c>false</c> otherwise.
 */
static bool tryWriteNewIndexPage(mdbSession_t* session, PagePointer_t* indexPage, const int32_t followSlot) {
    if (null(session) || null(indexPage)) return false;

    // Add index page to file
    PagePointer_t newPagePtr;
    if (!tryAppendAlignedPage(session, session->indexFile, sizeof(mdbIndexPage_t), &newPagePtr)) {
        mLOG("Failed to add index page")
        return false;
    }

    // Write index page
    auto newPageData = NEW(mdbIndexPage_t);
    bool ok = tryWriteIndexPage(session, newPageData, newPagePtr);
    FREE(&newPageData)

    if (!ok) {
        mLOG("Failed to write new index page")
        return false;
    }

    // Update old index page
    let offset = offsetof(mdbIndexPage_t, Links) + (sizeof(mdbLinkPair_t) * followSlot);
    if (!tryUpdateLinkPair(session, session->indexFile, *indexPage, sizeof(mdbIndexPage_t), static_cast<int32_t>(offset), newPagePtr)) {
        mLOG("Failed to update links to document")
        return false;
    }

    // Fix the CRC32
    ok = false;
    auto fullPage = NEW(mdbIndexPage_t);

    if (tryReadIndexPage(session, fullPage, *indexPage)) {
        ok = tryWriteIndexPage(session, fullPage, *indexPage);
    }
    if (!ok) {
        mLOG("Failed to update CRC32 on index page")
    }

    FREE(&fullPage)

    // Return data
    *indexPage = newPagePtr;
    return true;
}

/** Internal to <c>writeDataToStorage()</c>
 *
 * @param session an active database session
 * @param targetDataPagePtr page in data file to write into
 * @param pageBuffer allocated memory for reading and writing page
 * @param buffer data to write into pages
 * @param cursor position in <c>buffer</c> to start reading. This will be advanced by data written
 * @param remaining length of data still to be written. This will be decremented by data written
 * @returns <c>true</c> on success, <c>false</c> on error
 */
static bool writeFirstPageDataToStorageInternal(const mdbSession_t* session, const PagePointer_t targetDataPagePtr,
    mdbDataFirstPage_t* pageBuffer,
    const char* buffer, size_t* cursor, size_t* remaining) {

    // range checks
    auto dataThisPage = *remaining;
    if (dataThisPage > mdbDataFirstPage_t::BodyBytes) dataThisPage = mdbDataFirstPage_t::BodyBytes;
    if (dataThisPage > PageLengthMask) {
        mLOG("Data length mask logic is wrong!")
        return false;
    }

    // copy data into page
    pageBuffer->LengthHeader = FirstPageMarker | (dataThisPage & PageLengthMask);
    auto cur = *cursor;
    for (int32_t i = 0; i < dataThisPage; ++i) {
        pageBuffer->Body[i] = buffer[cur++];
    }

    // Write page to storage
    if (!tryWriteDataFirstPage(session, pageBuffer, targetDataPagePtr)) {
        mLOG("Failed to write data page")
        return false;
    }

    *cursor = cur;
    *remaining -= dataThisPage;
    return true;
}

/** Internal to <c>writeDataToStorage()</c>
 *
 * @param session an active database session
 * @param targetDataPagePtr page in data file to write into
 * @param pageBuffer allocated memory for reading and writing page
 * @param buffer data to write into pages
 * @param cursor position in <c>buffer</c> to start reading. This will be advanced by data written
 * @param remaining length of data still to be written. This will be decremented by data written
 * @returns <c>true</c> on success, <c>false</c> on error
 */
static bool writeLinkPageDataToStorageInternal(const mdbSession_t* session, const PagePointer_t targetDataPagePtr, PagePointer_t backLinkPagePtr,
    mdbDataLinkPage_t* pageBuffer,
    const char* buffer, size_t* cursor, size_t* remaining) {

    // range checks
    auto dataThisPage = *remaining;
    if (dataThisPage > mdbDataLinkPage_t::BodyBytes) dataThisPage = mdbDataLinkPage_t::BodyBytes;
    if (dataThisPage > PageLengthMask) {
        mLOG("Data length mask logic is wrong!")
        return false;
    }

    // copy data into page
    pageBuffer->LengthHeader = dataThisPage & PageLengthMask;
    pageBuffer->PreviousData.L1 = backLinkPagePtr;
    pageBuffer->PreviousData.L2 = InvalidLinkMarker;
    auto cur = *cursor;
    for (int32_t i = 0; i < dataThisPage; ++i) {
        pageBuffer->Body[i] = buffer[cur++];
    }
    setDataLinkPageCrc32(pageBuffer);

    // Write page to storage
    if (!tryWriteDataLinkPage(session, pageBuffer, targetDataPagePtr)) {
        mLOG("Failed to write data page")
        return false;
    }

    *cursor = cur;
    *remaining -= dataThisPage;
    return true;
}

/** Write data into an existing page into the data storage file
 * @param session an active database session
 * @param isFirstPage if <c>true</c>, this is the first page in a chain (back link is ignored). Otherwise this is a subsequent page
 * @param targetDataPagePtr page in data file to write into
 * @param backLinkPagePtr link to earlier data page, if any
 * @param buffer data to write into pages
 * @param cursor position in <c>buffer</c> to start reading. This will be advanced by data written
 * @param remaining length of data still to be written. This will be decremented by data written
 * @returns <c>true</c> on success, <c>false</c> on error
 */
static bool writeDataToStorage(
    const mdbSession_t* session, const bool isFirstPage, const PagePointer_t targetDataPagePtr, const PagePointer_t backLinkPagePtr,
    const char* buffer, size_t* cursor, size_t* remaining) {
    if (null(session) || null(buffer) || null(cursor) || null(remaining)) return false;

    if ((*remaining) < 1) return false;

    if (isFirstPage) {
        auto pageBuffer = NEW(mdbDataFirstPage_t);
        if (null(pageBuffer)) return false;
        let result = writeFirstPageDataToStorageInternal(session, targetDataPagePtr, pageBuffer, buffer, cursor, remaining);
        FREE(&pageBuffer)
        return result;
    } else {
        auto pageBuffer = NEW(mdbDataLinkPage_t);
        if (null(pageBuffer)) return false;
        let result = writeLinkPageDataToStorageInternal(session, targetDataPagePtr, backLinkPagePtr, pageBuffer, buffer, cursor, remaining);
        FREE(&pageBuffer)
        return result;
    }
}

/**
 * Try to allocate and initialise a number of data pages
 * @param session active DB session
 * @param dataPagesRequired number of pages to allocate
 * @param firstDataPage pointer to first of the allocated pages, if any
 * @return <c>true</c> if all pages were allocated, <c>false</c> otherwise.
 */
static bool tryAllocatePageBatch(mdbSession_t* session, const int32_t dataPagesRequired, PagePointer_t* firstDataPage) {
    if (dataPagesRequired < 1 || dataPagesRequired > LinkPointerMask) return false;
    if (!null(firstDataPage)) *firstDataPage = InvalidLinkMarker;

    constexpr int32_t pageSize = sizeof(mdbDataFirstPage_t);

    // Check session is ready
    if (null(session)) return false;
    if (!tryWakeFreeList(session)) return false;
    if (!tryWakeDataFile(session)) return false;

    // Write the page multiple times (expands the storage file; does not need valid page data)
    for (int32_t i = 0; i < dataPagesRequired; ++i) {
        PagePointer_t newPageIndex;
        if (!tryAppendAlignedPage(session, session->dataFile, pageSize, &newPageIndex)) {
            mLOG("Failed to allocate all pages")
            return false;
        }
        if (i == 0 && !null(firstDataPage)) *firstDataPage = newPageIndex;
    }

    return true;
}

/** Internal to <c>searchIndexForKey()</c>
 * Search a single b-tree page for a key, and return the link to data
 * @param page loaded page data
 * @param key key to find
 * @param findEmpty if <c>true</c>, return the first unused slot found in the search
 * @param foundIndexPage [Optional] page pointer to index file for the found item.
 *                       If no key found, this is the last index page checked.
 * @param bTreeIndex [Optional] Index of b-tree data where the key was found.
 *                   If no key found, this is the index of the link-out slot on <c>foundIndexPage</c>
 * @param foundDataPage [Optional] page pointer to data file for the found key
 * @returns <c>true</c> if key or slot is found. If <c>false</c>, <c>foundIndexPage</c> may point to the next index page to search.
 */
static bool searchIndexPageForKeyInternal(
    mdbIndexPage_t* page,
    const uint32_t key, const bool findEmpty,
    PagePointer_t* foundIndexPage, int32_t* bTreeIndex, PagePointer_t* foundDataPage
) {

    if (!null(foundDataPage)) *foundDataPage = InvalidLinkMarker; // Set dead link until we find something
    if (!null(bTreeIndex)) *bTreeIndex = -1; // set invalid until we find something

    if (null(page)) return false;

    int32_t currentIndex = 0;

    // Level sizes: 1; 2;    4;    8;     16;     32;
    // Indexes:     0; 1..2; 3..6; 7..14; 15..30; 30..61;

    while (currentIndex < mdbIndexPage_t::DataSize) {
        const auto [Key, Links] = page->Data[currentIndex];

        if (Key == key) {
            if (tryFollowLink(&Links, foundDataPage)) return true; // Slot points at data
            if (findEmpty) return true; // We are looking for empty slots too
            return false; // link exists, but points to deleted item
        }

        // If slot is empty, and we want an empty slot, return it.
        if (findEmpty) {
            if (!null(bTreeIndex)) *bTreeIndex = currentIndex;
            return true;
        }

        // Move on to next slot
        int32_t nextIndex;
        if (key < Key) { // Follow 'left' branch
            nextIndex = (2 * currentIndex) + 1;
        } else { // follow 'right' branch
            nextIndex = 2 * (currentIndex + 1);
        }

        // If we would walk off
        if (nextIndex > 61) break;
        currentIndex = nextIndex;
    }

    // Not found in this page, try to find the next page to test
    let nextLinkIndex = currentIndex - 30;
    if (!null(bTreeIndex)) *bTreeIndex = nextLinkIndex;
    let nextLink = page->Links[nextLinkIndex]; // 0..31
    tryFollowLink(&nextLink, foundIndexPage);

    // Key not found on this page
    return false;
}

/** Internal to <c>searchIndexForKey()</c>
 * Try to find the page and position in the index that matches a given key
 * @param session active DB session
 * @param pageBuffer working memory (must be allocated)
 * @param key key to find
 * @param findEmpty if <c>true</c>, return the first unused slot found in the search
 * @param foundIndexPage [Optional] page pointer to index file for the found item.
 *                       If no key found, this is the last index page checked.
 * @param bTreeIndex [Optional] Index of b-tree data where the key was found.
 *                   If no key found, this is the index of the link-out slot on <c>foundIndexPage</c>
 * @param foundDataPage [Optional] page pointer to data file for the found key
 * @returns <c>true</c> if key or slot is found, <c>false</c> otherwise
 * */
static bool searchIndexForKeyInternal(
    const mdbSession_t* session, mdbIndexPage_t* pageBuffer,
    const uint32_t key, const bool findEmpty,
    PagePointer_t* foundIndexPage, int32_t* bTreeIndex, PagePointer_t* foundDataPage
) {
    // Start at root page
    PagePointer_t nextPage = PageZero;
    PagePointer_t currentPage = PageZero;
    PagePointer_t dataPage = InvalidLinkMarker;

    while (isValidPointer(currentPage)) {

        // Read the page we're pointing at
        if (!tryReadIndexPage(session, pageBuffer, currentPage)){
            mLOG("Could not read index at %d", currentPage)
            return false;
        }

        // Read through this B-tree
        nextPage = currentPage;
        if (searchIndexPageForKeyInternal(pageBuffer, key, findEmpty, &nextPage, bTreeIndex, &dataPage)) {
            if (!null(foundDataPage)) *foundDataPage = dataPage;
            if (!null(foundIndexPage)) *foundIndexPage = nextPage;
            return true;
        }

        // If not found, try to go to the next index page
        if (!isValidPointer(nextPage)) {
            return false; // Ran out of pages
        }
        if (nextPage == currentPage) {
            mLOG("Circular link at %x -> %x", currentPage, nextPage)
            return false;
        }

        // Move to next page
        currentPage = nextPage;
    }
    return false;

}

/** Search the given index file for a key.
 * @param session active DB session
 * @param key key to search for
 * @param findEmpty if <c>true</c>, return the first unused slot found in the search
 * @param foundIndexPage [Optional] page pointer to index file for the found item.
 *                       If no key found, this is the last index page checked.
 * @param bTreeIndex [Optional] Index of b-tree data where the key was found.
 *                   If no key found, this is the index of the link-out slot on <c>foundIndexPage</c>
 * @param foundDataPage [Optional] page pointer to data file for the found key
 * @returns <c>true</c> if the key or slot was found, <c>false</c> otherwise
 */
static bool searchIndexForKey(
    const mdbSession_t* session,
    const uint32_t key, const bool findEmpty,
    PagePointer_t* foundIndexPage, int32_t* bTreeIndex, PagePointer_t* foundDataPage) {

    if (null(session)) return false;

    auto pageBuffer = NEW(mdbIndexPage_t);
    if (null(pageBuffer)) return false;

    bool found = false;
    if (!null(session->cacheFile)) {
        found = searchIndexForKeyInternal(
            session, pageBuffer, key,
            findEmpty, foundIndexPage,
            bTreeIndex, foundDataPage);
    }
    if (!found || !session->cacheIsComplete) {
        found = searchIndexForKeyInternal(
            session, pageBuffer, key,
            findEmpty, foundIndexPage,
            bTreeIndex, foundDataPage);
    }

    FREE(&pageBuffer)

    return found;
}

/** Scan a single free list page looking for an available slot
 * @param page loaded page data
 * @param nextPage [Optional] if slot is not found, this will contain the link to the next free page
 * @param foundDataPage [Optional] if slot is found, the data page pointer is written here
 * @param slotIndex [Optional] if slot is found, the slot index is written here
 * @returns <c>true</c> if a free page is found, <c>false</c> otherwise.
 */
static bool searchFreePageInternal(const mdbFreePage_t* page, PagePointer_t* nextPage, PagePointer_t* foundDataPage, int32_t* slotIndex) {
    if (!null(nextPage)) *nextPage = InvalidLinkMarker;
    if (!null(foundDataPage)) *foundDataPage = InvalidLinkMarker;
    if (!null(slotIndex)) *slotIndex = -1;

    if (null(page)) return false;

    for (int32_t i = 0; i < mdbFreePage_t::SlotCount; i++) {
        if (isValidPointer(page->Pages[i])) {
            if (!null(slotIndex)) *slotIndex = i;
            if (!null(foundDataPage)) *foundDataPage = page->Pages[i];
            return true;
        }
    }

    tryFollowLink(&page->NextFreePage, nextPage);
    return false;
}

/** Scan a single free list page, try to insert a new link in the first available slot.
 * Page is modified in place, and <b>not</b> written to storage.
 * @param page loaded page data
 * @param link data page pointer to write
 * @returns <c>true</c> if slot was written, <c>false</c> if no slots available.
 */
static bool tryWriteEntryToFreePage(mdbFreePage_t* page, const PagePointer_t link) {
    if (null(page)) return false;

    for (PagePointer_t & Page : page->Pages) {
        if (!isValidPointer(Page)) {
            Page = link;
            return true;
        }
    }

    return false;
}

/** Scan the free list looking for an available free data page
 * @param session active DB session
 * @param pageBuffer working memory (must be allocated)
 * @param foundDataPage [Optional] page pointer to data file for the found page
 * @param sourceFreePage [Optional] page pointer in free-list file where the free slot was found
 * @param slotIndex [Optional] index into found page where link was found
 * @returns <c>true</c> if a free page was found, <c>false</c> if all pages are allocated.
 */
static bool tryFindFreeDataPageInternal(
    const mdbSession_t* session, mdbFreePage_t* pageBuffer,
    PagePointer_t* foundDataPage, PagePointer_t* sourceFreePage, int32_t* slotIndex
) {
    // Start at root page
    PagePointer_t nextPage = PageZero;
    PagePointer_t currentPage = PageZero;
    PagePointer_t dataPage = InvalidLinkMarker;

    while (isValidPointer(currentPage)) {
        // Read the page we're pointing at
        if (!tryReadFreePage(session, pageBuffer, currentPage)){
            mLOG("File was truncated")
            return false;
        }

        // Read through this page
        if (searchFreePageInternal(pageBuffer, &nextPage, &dataPage, slotIndex)) {
            if (!null(foundDataPage)) *foundDataPage = dataPage;
            if (!null(sourceFreePage)) *sourceFreePage = currentPage;
            return true;
        }

        // If not found, try to go to the next free page
        if (!isValidPointer(nextPage)) {
            return false; // Ran out of pages
        }
        if (nextPage == currentPage) {
            mLOG("Circular link at %x -> %x", currentPage, nextPage)
            return false;
        }

        // Move to next page
        currentPage = nextPage;
    }
    return false;
}

/**
 *
 * @param session an active database session
 * @param endPage last page in the document
 * @param freePageBuffer allocated buffer
 * @param dataPageBuffer
 * @return
 */
static bool markDocumentUnfreeInternal(const mdbSession_t* session, const PagePointer_t endPage, mdbFreePage_t* freePageBuffer, mdbDataLinkPage_t* dataPageBuffer) {
    if (null(session) || null(freePageBuffer) || null(dataPageBuffer)) return false;

    auto currentDataPage = endPage;

    // Walk each page to be marked un-free
    while (isValidPointer(currentDataPage)) {

        // Walk each free page
        PagePointer_t freePagePtr = 0; // start at first free page
        while (isValidPointer(freePagePtr)) {

            // Read the page we're pointing at
            if (!tryReadFreePage(session, freePageBuffer, freePagePtr)){
                mLOG("Free file was truncated")
                return false;
            }

            // Scan single page for a match
            for (auto & slot : freePageBuffer->Pages) {
                if (isValidPointer(slot) && slot == currentDataPage) {
                    // Found the free marker for this data page.
                    // Overwrite with invalid link
                    slot = InvalidLinkMarker;

                    if (!tryWriteFreePage(session, freePageBuffer, freePagePtr)) {
                        mLOG("Failed to write to free file")
                        return false;
                    }
                    freePagePtr = InvalidLinkMarker; // break out to next data page
                    break;
                }
            }

            // Try to move to next page if we didn't find target on this page
            if (isValidPointer(freePagePtr)) {
                PagePointer_t nextPage = InvalidLinkMarker;
                if (!tryFollowLink(&freePageBuffer->NextFreePage, &nextPage)
                    || nextPage == freePagePtr) {
                    mLOG("Circular link at %x -> %x", freePagePtr, nextPage)
                    return false;
                }
                freePagePtr = nextPage;
            }
        }

        // Read current page, move to next data page if valid
        if (!tryReadDataLinkPage(session, dataPageBuffer, currentDataPage)) {
            mLOG("Failed to read data page at %d", currentDataPage)
            return false;
        }
        if (isFirstDataPage(dataPageBuffer)) {
            currentDataPage = InvalidLinkMarker;
        } else {
            tryFollowLink(&dataPageBuffer->PreviousData, &currentDataPage);
        }
    }
    return true;
}

/** Walk back through a document and remove its pages from the free list
 * @param session active database session
 * @param endPage last page in the document
 * @returns <c>false</c> if any errors occur
 */
static bool markDocumentUnfree(const mdbSession_t* session, const PagePointer_t endPage) {
    if (null(session)) return false;
    if (!isValidPointer(endPage)) return false;

    auto freePageBuffer = NEW(mdbFreePage_t);      // to update pages
    auto dataPageBuffer = NEW(mdbDataLinkPage_t); // to read list of links

    let result = markDocumentUnfreeInternal(session, endPage, freePageBuffer, dataPageBuffer);

    FREE(&dataPageBuffer)
    FREE(&freePageBuffer)

    return result;
}

/** Try to find a data page from the free list. Does not change the state of any found page
 * @param session active DB session
 * @param foundDataPage [Optional] page pointer to free page
 * @param sourceFreePage [Optional] page pointer in free-list file where the free slot was found
 * @param slotIndex [Optional] index into found page where link was found
 * @returns <c>true</c> if a free page was found, <c>false</c> if all pages are allocated.
 */
static bool tryFindFreeDataPage(const mdbSession_t* session, PagePointer_t* foundDataPage, PagePointer_t* sourceFreePage, int32_t* slotIndex) {
    if (null(session)) return false;

    auto pageBuffer = NEW(mdbFreePage_t);
    if (null(pageBuffer)) return false;

    let found = tryFindFreeDataPageInternal(session, pageBuffer, foundDataPage, sourceFreePage, slotIndex);

    FREE(&pageBuffer)

    return found;
}

/** Write a new blank free page to the end of the free list file
 * @param session active database session
 * @param pageBuffer allocated memory for reading and writing pages
 * @param newPage [Optional] pointer to new page will be written here
 * @returns <c>true</c> if page written successfully, <c>false</c> otherwise
 */
static bool tryWriteNewFreePage(mdbSession_t* session, mdbFreePage_t* pageBuffer, PagePointer_t* newPage) {
    // Check session is ready
    if (!tryWakeFreeList(session)) return false;

    constexpr int32_t pageSize = sizeof(mdbFreePage_t);

    // Build blank data file
    pageBuffer->CRC32 = 0;
    pageBuffer->NextFreePage.L1 = InvalidLinkMarker;
    pageBuffer->NextFreePage.L2 = InvalidLinkMarker;
    for (auto &slot : pageBuffer->Pages) {
        slot = InvalidLinkMarker;
    }

    PagePointer_t newPagePtr;
    if (!tryAppendAlignedPage(session, session->freeFile, pageSize, &newPagePtr)) {
        mLOG("Failed to allocate page")
        return false;
    }

    if (!null(newPage)) *newPage = newPagePtr;

    // Write the page
    if (!tryWriteFreePage(session, pageBuffer, newPagePtr)) {
        mLOG("Failed to write free page")
        return false;
    }
    return true;
}

/** Internal to <c>tryWriteFreeListRange()</c>
 * Try to add a set of contiguous data pages to the free list
 *
 * @param session active database session
 * @param firstPage page with the lowest page pointel
 * @param numberOfPages number of pages to add. Can be <c>1</c> for a single page
 * @param pageBuffer allocated memory for reading and writing pages
 * @returns <c>true</c> if pages added to free list, <c>false</c> otherwise.
 */
static bool tryWriteFreeListRangeInternal(mdbSession_t* session, const PagePointer_t firstPage, const int32_t numberOfPages, mdbFreePage_t* pageBuffer) {
    // Walk through pages, try to put as many free links as possible
    // Any time we can't put any link, write a new page
    // Start at root page
    PagePointer_t nextPage = PageZero;
    PagePointer_t currentPage = PageZero;
    PagePointer_t linkToWrite = firstPage;

    int32_t remainingPages = numberOfPages;
    bool pageIsDirty = false;

    while (isValidPointer(currentPage)) {
        // Read the page we're pointing at
        if (!tryReadFreePage(session, pageBuffer, currentPage)) {
            mLOG("File was truncated")
            return false;
        }

        // Try to write as many links to this free page as we can
        while (remainingPages > 0 && tryWriteEntryToFreePage(pageBuffer, linkToWrite)) {
            pageIsDirty = true;
            linkToWrite++;
            remainingPages--;
        }

        // Write page back to storage if needed
        if (pageIsDirty) {
            if (!tryWriteFreePage(session, pageBuffer, currentPage)) {
                mLOG("Failed to update free page")
                return false;
            }
            pageIsDirty = false;
        }

        // Check to see if more links need to be written
        if (remainingPages < 1) {
            return true; // all done
        }

        // If we could not write free slot, try to go to the next free page
        if (!tryFollowLink(&pageBuffer->NextFreePage, &nextPage) || !isValidPointer(nextPage)) {
            // If no more free pages, write another one and update `nextPage` to point to it
            if (!tryWriteNewFreePage(session, pageBuffer, &nextPage)) {
                mLOG("Failed to write new free page")
                return false;
            }
        }
        if (nextPage == currentPage) {
            mLOG("Circular link at %x -> %x", currentPage, nextPage)
            return false;
        }

        // Move to next page
        currentPage = nextPage;
    }
    return false;
}

/** Try to add a set of contiguous data pages to the free list
 * @param session active database session
 * @param firstPage page with the lowest page pointel
 * @param numberOfPages number of pages to add. Can be <c>1</c> for a single page
 * @returns <c>true</c> if pages added to free list, <c>false</c> otherwise.
 */
static bool tryWriteFreeListRange(mdbSession_t* session, const PagePointer_t firstPage, const int32_t numberOfPages) {
    if (null(session)) return false;
    if (!isValidPointer(firstPage)) return false;
    if (numberOfPages < 1) return false;

    auto pageBuffer = NEW(mdbFreePage_t);
    if (null(pageBuffer)) return false;

    let result = tryWriteFreeListRangeInternal(session, firstPage, numberOfPages, pageBuffer);

    FREE(&pageBuffer)

    return result;
}

/** Internal to <c>mdb_read()</c>
 * Copy data from a document to a buffer.
 * @param session active database session
 * @param buffer buffer to write data into
 * @param bufferSize size of buffer
 * @param offset offset into document where copying should start
 * @param pageBuffer allocated data for reading pages
 * @param docEndPtr pointer to last page in document.
 * @returns length of data copied. <c>0</c> on end-of-document, <c>-1</c> on error.
 */
static int32_t copyDocToBufferInternal(const mdbSession_t* session, uint8_t* buffer, size_t bufferSize, size_t offset, mdbDataLinkPage_t* pageBuffer, PagePointer_t docEndPtr) {
    // The backward links are strong for crash safety, but weak when it comes to trying to read in sequence.
    // Small sequences of pages are no problem, but for very large documents,
    // we have a trade-off to make: either use lots of RAM to keep track of the page list,
    // or limit RAM use and pay by traversing the list multiple times.
    // This is optimised for documents under 512kb, so I'm taking a hybrid approach.
    // We keep track of the last 11 pages and their length.
    // If we don't cover `offset` with that, we start scanning again from the end,
    // but with the last page we got to and it's offset as a stopping point.
    // We can keep looping like that until we find the offset (checking BEFORE following link)

    constexpr auto pageRefCount = 11;
    PagePointer_t stopPage  = InvalidLinkMarker;
    uint32_t stopPageOffset = 0;
    uint32_t pages[pageRefCount]; // page pointers
    uint8_t lengths[pageRefCount]; // page lengths
    uint32_t startOffsets[pageRefCount]; // page offsets of the start of page
    uint32_t endOffsets[pageRefCount]; // page offsets of the start of page
    PagePointer_t pageCursor = docEndPtr;
    int32_t bytesCopied = 0;

    int16_t pageIdx; // index into `pages[]`

    // Until we find a page for the offset
    while (true) {
        pageIdx = 0;

        // Walk pages back, filling `pages[]`, until we find `stopPage` or the first page
        while (true) {
            if (!tryReadDataLinkPage(session, pageBuffer, pageCursor)) {
                mLOG("Failed to read data page at %d", pageCursor)
                return -1;
            }

            pages[pageIdx]   = pageCursor & LinkPointerMask;
            lengths[pageIdx] = pageBuffer->LengthHeader & PageLengthMask;

            if (!tryFollowLink(&pageBuffer->PreviousData, &pageCursor)) break; // end of page chain: found bottom of doc
            if (pageCursor == stopPage) break; // found the desired end page

            // If the page list is full, bump one off the list
            // We could replace this with a proper circular buffer if needed
            pageIdx++;
            if (pageIdx >= pageRefCount) {
                pageIdx--;
                for (auto i = 0; i < pageRefCount - 1; i++) {
                    pages[i] = pages[i+1];
                    lengths[i] = lengths[i+1];
                }
            }
        }

        // Calculate page start and end offsets
        // We are going from 'start-most' page to 'end-most'
        startOffsets[pageIdx] = stopPageOffset;
        endOffsets[pageIdx]   = startOffsets[pageIdx] + lengths[pageIdx];
        for (auto i = pageIdx - 1; i >= 0; --i) {
            startOffsets[i] += startOffsets[i + 1] + lengths[i + 1]; // offset of first byte
            endOffsets[i]   = startOffsets[i] + lengths[i] - 1; // offset of last byte
        }

        // Try to find an index that bounds the requested offset
        bool found = false;
        for (auto i = pageIdx; i >= 0; --i) {
            if (startOffsets[i] <= offset && endOffsets[i] >= offset) {
                // This page contains at least one byte from offset
                found   = true;
                pageIdx = i; // walk 'forward' to starting page (used in read-out loop)
                break;
            }
        }

        if (found) break; // move on to read-out

        // If we didn't find the offset, and we're at the end of the document,
        // then we have run out of document.
        if (!isValidPointer(pages[0]) || pages[0] == docEndPtr) {
            return 0;
        }

        // Reset start conditions
        stopPage       = pages[0];
        stopPageOffset = endOffsets[0] + 1; // Offset of first byte of next page. TODO: check the logic here.
        // Then loop again to read next batch of pages
    }

    // Read into buffer
    for (auto i = pageIdx; i >= 0; --i) { // each page
        if (bytesCopied >= bufferSize) break;

        // copy bytes, skipping if any before offset
        if (!tryReadDataLinkPage(session, pageBuffer, pages[i])) {
            mLOG("Failed to read data page at %d", pages[i])
            return -1;
        }

        bool anyCopied = false;
        let pageLength = pageBuffer->LengthHeader & PageLengthMask;
        for (auto j = 0; j < pageLength; ++j) {
            if (j + startOffsets[i] < offset) continue;
            buffer[bytesCopied++] = pageBuffer->Body[j];
            anyCopied = true;
        }

        if (!anyCopied) {
            mLOG("Unexpected empty page at %d", i)
            break;
        }
        // End when all data copied
    }

    return bytesCopied;
}

#pragma endregion "Internal functions"

#pragma region "Public functions"

/** Check index to see if the given key has data stored
 * @param session a valid MicroDb session (with Type name)
 * @param key a key to look up
 * @returns <c>true</c> if the key is stored, <c>false</c> if not stored or if there is an error
 */
bool mdb_exists(mdbSession_t* session, const uint32_t key) {
    PagePointer_t pointer = InvalidLinkMarker;

    if (null(session)) return false;
    tryWakeCache(session);
    if (!tryWakeIndex(session)) return false;

    if (searchIndexForKey(session, key, false, nullptr, nullptr, &pointer)) {
        return isValidPointer(pointer);
    }
    return false;
}

/** Try to read data from a document
 * @param session a valid MicroDb session (with Type name)
 * @param key a key to look up
 * @param offset offset into document data to start reading
 * @param buffer buffer to write document data into
 * @param bufferSize maximum number of bytes to read
 * @returns number of bytes read, or <c>-1</c> on error or document not found.
 * @remark This may return less than <c>bufferSize</c> even if not at the end of the document.
 *         Keep reading until bytes read are zero.
 */
int32_t mdb_read(mdbSession_t* session, const uint32_t key, size_t offset, char* buffer, const size_t bufferSize) {
    if (null(session) || null(buffer) || bufferSize <= 0) return -1;

    tryWakeCache(session);
    if (!tryWakeIndex(session)) return false;
    if (!tryWakeDataFile(session)) return false;

    PagePointer_t indexPage;
    int32_t indexSlot;
    PagePointer_t dataPage;

    // Try to find the document head
    if (!searchIndexForKey(session, key, false, &indexPage, &indexSlot, &dataPage)) {
        mLOG("Not found")
        return -1;
    }

    // Search back in pages to find start, tracking page links (just real ones)
    // Find first page, then walk back until offset
    auto pageBuffer = NEW(mdbDataLinkPage_t);

    let result = copyDocToBufferInternal(session, reinterpret_cast<uint8_t*>(buffer), bufferSize, offset, pageBuffer, dataPage);

    FREE(&pageBuffer);

    return result;
}

/** Write a document, deleting any existing data
 * @param session a valid MicroDb session (with Type name)
 * @param key a key to write data for
 * @param buffer buffer to read document data from
 * @param size number of bytes to write into database
 * @returns <c>true</c> if the key is stored, <c>false</c> if not stored or if there is an error
 */
bool mdb_overwrite(mdbSession_t* session, const uint32_t key, const char* buffer, const int32_t size) {
    if (null(session) || null(buffer) || size <= 0) return false;

    // PLAN:
    // 1. Calculate data pages required (???)
    // 2. Try to get pages from free list, or write new pages
    // 3. Write data to data file
    // 4. Find index entry for existing data
    //    Or find a free index slot
    //    Or write a new index page
    // 5. Set new index links
    // 6. write old pages to free list (if we have existing data)
    //    Set pointers and CRC to invalid on freed pages

    // Use this to allocate new pages in a block if we don't have enough free pages
    int32_t dataPagesRequired = calculateDataPages(true, size);

    // To save allocated memory, we will get new pages and fill them one-by-one.

    bool isFirstPage = true;
    size_t remaining = size;
    size_t cursor = 0;
    PagePointer_t prevDataPagePtr = InvalidLinkMarker;
    PagePointer_t targetDataPagePtr = InvalidLinkMarker;

    if (!tryWakeFreeList(session)) {
        mLOG("Failed to allocate free list file!")
        return false;
    }
    if (!tryWakeIndex(session)) {
        mLOG("Failed to allocate index file!")
        return false;
    }
    if (!tryWakeDataFile(session)) {
        mLOG("Failed to allocate data file!")
        return false;
    }

    while (remaining > 0) {
        if (dataPagesRequired < 1) {
            mLOG("Error in page math!")
            return false;
        }
        if (!tryFindFreeDataPage(session, &targetDataPagePtr, nullptr, nullptr)) { // find a free page
            // Allocate a batch of new data pages, return the first one. All pages will be sequential
            if (!tryAllocatePageBatch(session, dataPagesRequired, &targetDataPagePtr)) {
                mLOG("Failed to allocate pages!")
                return false;
            }
            // Write a batch of pages to free list (targetDataPage..dataPagesRequired)
            if (!tryWriteFreeListRange(session, targetDataPagePtr, dataPagesRequired)) {
                mLOG("Failed to write free pages")
                return false;
            }
        }

        // Write data to page and into storage, advancing pointers. Don't remove from free list yet
        if (!writeDataToStorage(session, isFirstPage, targetDataPagePtr, prevDataPagePtr, buffer, &cursor, &remaining)) {
            mLOG("Failed to write data to storage")
            return false;
        }

        // Next page should point to the one we just wrote
        prevDataPagePtr = targetDataPagePtr;
        dataPagesRequired--;
        isFirstPage = false;
    }

    let endDataPage = prevDataPagePtr;
    PagePointer_t indexPage = InvalidLinkMarker;

    int32_t indexSlot;
    PagePointer_t oldDataPage;
    if (!searchIndexForKey(session, key, false, &indexPage, &indexSlot, &oldDataPage)) {
        if (!searchIndexForKey(session, key, true, &indexPage, &indexSlot, &oldDataPage)) {
            // Write a new index page
            // Before calling, `indexPage` is the end of the search path,
            // and `indexSlot` is the link slot (currently invalid)
            if (!tryWriteNewIndexPage(session, &indexPage, indexSlot)) {
                mLOG("Failed to extend index")
                return false;
            }
        }
    }

    // Remove all pages in the document from the free list
    markDocumentUnfree(session, endDataPage);

    // Note: If we crash between here and updating the index, we will leak data pages.
    //       We could use `StaleLinkMarker` in the free list to fix this.

    // Update index
    if (!tryUpdateIndexEntry(session, indexPage, indexSlot, key, endDataPage)) {
        mLOG("Failed to update links to document")
        return false;
    }

    // TODO: update cache if it exists

    return true;
}

/** Write a document, adding to any existing data
 * @param session a valid MicroDb session (with Type name)
 * @param key a key to write data for
 * @param buffer buffer to read document data from
 * @param size number of bytes to write into database
 * @returns <c>true</c> if the key is stored, <c>false</c> if not stored or if there is an error
 *
 * @remark writing a document in a large number of small append calls wastes space in the database storage
 */
bool mdb_append(mdbSession_t* session, uint32_t key, const char* buffer, int32_t size) {
    if (null(session) || null(buffer)) return false;

    // PLAN:
    // 1. Find index entry for existing data
    //    If nothing, run mdb_overwrite(), and return
    // If index found:
    // 2. Calculate data pages required
    // 3. Try to get pages from free list, or write new pages
    // 4. Write data to data file, linking to existing data
    // 5. Update index links
    return false;
}

/** Delete a key and its data, if present
 * @param session a valid MicroDb session (with Type name)
 * @param key a key to delete
 * @returns <c>true</c> if the key is removed, <c>false</c> if not present or if there is an error
 */
bool mdb_delete(mdbSession_t* session, uint32_t key) {
    if (null(session)) return false;

    // PLAN:
    // 1. Find index entry for existing data
    // 2. Set pointers to invalid
    // 3. Add data pages to free list
    //    Set pointers and CRC to invalid on freed pages
    return false;
}
#pragma endregion "Public functions"
