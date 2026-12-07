#include "library.h"

#include <cstdlib>

#include "mdb_util.h"

/** Shorthand for <c>const auto</c> */
#define let const auto

#define int static_assert(false, "Use better integer types")
#define long static_assert(false, "Use better integer types")

#pragma region "Flags and masks"

constexpr uint32_t InvalidLinkMarker = 0xFF000000; //!< Marker for invalid links
constexpr uint32_t LinkPointerMask   = 0x00FFffFF; //!< Mask for link pointer (16 million page limit)
constexpr uint8_t FirstPageMarker = 0xE0; //!< Marker for first page in document (<c>mdbDataFirstPage_t</c>)
constexpr uint8_t PageLengthMask = 0x1F; //!< Mask for length of data in page

constexpr uint32_t HalfKey   = 0x7FffFFff; //!< Half the range of keys (implicit first item in index pages)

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

/*
    [6048:Data (63 entry implicit B-tree of {[32:Index], [32:L1], [32:L2]})]
    [2048:Links (32 entry links to further B-trees {[32:L1][32:L2]})]
    [32:CRC32]
*/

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
    mdbLinkPair_t NextFreePage; //!< Links to next free page
    PagePointer_t Pages[251]; //!< List of free pages
    Crc32_t CRC32; //!< checksum of entire page
} mdbFreePage_t;

/** Structure for the first page in a document.
 * This will be the structure for a one-page document,
 * and the last page in a chain.
 */
typedef struct mdbDataFirstPage_t {
    uint8_t LengthHeader; //!< Length of data ON THIS PAGE, with <c>FirstPageMarker</c>
    uint8_t Body[27]; //!< Data stored in page
    Crc32_t CRC32; //!< checksum of entire page
} mdbDataFirstPage_t;

/** Structure for the link pages in a multi-page document */
typedef struct mdbDataLinkPage_t {
    uint8_t LengthHeader; //!< Length of data ON THIS PAGE, with <c>FirstPageMarker</c>
    uint8_t Body[19]; //!< Data stored in page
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
 * @param read function to read data
 * @param write function to write data
 *
 * @returns pointer to configuration object, or <c>nullptr</c> if configuration failed.
 */
mdbConfig_t* mdb_configure(
    const size_t sizeLimit,
    const mdb_OpenFile_t open, const mdb_CloseFile_t close,
    const mdb_Read_t read, const mdb_Write_t write
) {
    if (sizeLimit < MinimumStorageSize) {
        LOG("Invalid size. Expected at least %lld, got %lld.", MinimumStorageSize, sizeLimit)
        return nullptr;
    }

    if (null(open) || null(close) || null(read) || null(write)) {
        LOG("Configuration must supply all file functions")
        return nullptr;
    }

    let result = NEW(mdbConfig_t);
    if (null(result)) {
        LOG("Failed to allocate memory")
        return nullptr;
    }

    result->sizeLimit = sizeLimit;
    result->open = open;
    result->close = close;
    result->read = read;
    result->write = write;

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
        LOG("Invalid type name '%s'. Must be 4 characters in the range '0'..'9', 'A'..'Z'.", typeName)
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

/** Check a link pair to see if it can be followed.
 * @param link link pair to inspect
 * @param pagePtr [Optional] if the link can be followed, the page pointer is written here
 * @returns <c>true</c> if of of the links is valid, <c>false</c> if both are invalid.
 */
static bool canFollowLink(const mdbLinkPair_t* link, PagePointer_t* pagePtr) {
    if (null(link)) return false;

    let v1 = (link->L1 & InvalidLinkMarker) == 0;
    let v2 = (link->L2 & InvalidLinkMarker) == 0;

    if (v1 && v2) {
        LOG("Broken links: both valid (%d, %d)", link->L1, link->L2)
        return false;
    }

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

    LOG("Cache loading is not yet implemented")
    return false;
}

/** Return <c>true</c> if the pointer is marked as valid */
static bool isValidPointer(const uint32_t ptr) {
    return (ptr & InvalidLinkMarker) == 0;
}

static uint32_t rawCrc32(void* data, size_t length) {
    auto crc = crc32_start();
    auto raw = static_cast<uint8_t*>(data);
    let end = length - sizeof(Crc32_t);

    for (size_t i = 0; i < end; ++i) {
        crc32_feed(&crc, *(raw++));
    }
    return crc32_finish(&crc);
}

static bool isIndexPageValid(mdbIndexPage_t* page) {
    let expected = rawCrc32(page, sizeof(mdbIndexPage_t));
    return page->CRC32 == expected;
}

/** Update the CRC32 value for an index page */
static void setIndexPageCrc32(mdbIndexPage_t* page) {
    page->CRC32 = rawCrc32(page, sizeof(mdbIndexPage_t));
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
        LOG("Failed to open file '%s'", name)
        return false;
    }
    LOG("Opened file '%s'", name)

    // Test if first page is in place: at least one of the first two links should have the invalid mark
    uint8_t links[8] = {};
    let read = session->store->read(session->indexFile, 0, links, 8);

    if (read < 8 || (links[0] != 0xFF && links[4] != 0xFF)) {
        LOG("File '%s' is empty, will fill with empty index page", name)
        auto page = NEW(mdbIndexPage_t);
        if (null(page)) {
            LOG("Failed to create new index page")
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
        setIndexPageCrc32(page);

        constexpr size_t expectedLength = sizeof(mdbIndexPage_t);
        let written = session->store->write(session->indexFile, 0, reinterpret_cast<const uint8_t*>(page), expectedLength);

        FREE(&page)

        if (written < expectedLength) {
            LOG("Failed to write new index page")
            return false;
        }
        LOG("File '%s' written with root index page", name)
    }

    return true;
}

bool tryFindKeyInternal(mdbSession_t* session, void* file, mdbIndexPage_t* page, const uint32_t key, PagePointer_t* page_pointer) {
    constexpr uint32_t bufLength = sizeof(mdbIndexPage_t);

    PagePointer_t nextPage = InvalidLinkMarker;
    PagePointer_t dataPage = InvalidLinkMarker;
    uint32_t position = 0;

    while (true) {
        let read = session->store->read(file, position, reinterpret_cast<uint8_t*>(page), bufLength);
        if (read < bufLength) return false;

        if (!isIndexPageValid(page)) {
            LOG("Found corrupt page at position %d.", position)
            // TODO: maybe try reading next page in sequence to recover?
            return false;
        }

        // TODO: Read through the B-tree, return if found
        if (searchBtree(page->Data, key, &dataPage, &nextPage)) {
            if (!null(page_pointer)) *page_pointer = dataPage;
            return true;
        }

        // If not found, try to go to the next page
        if (pickDestination(page->L1, page->L2, &nextPage)) {
            if (!isValidPointer(nextPage)) return false;

            position = nextPage * sizeof(mdbIndexPage_t); // byte offset of next page
            continue;
        }

        return false;
    }
}

/** Search the given index file for a key.
 * @param file file to search. Must be <c>session->cacheFile</c> or <c>session->indexFile</c>
 * @param key key to search for
 * @param pagePointer [Optional] if key is found, the data page pointer for the end of the document is written here.
 * @returns <c>true</c> if the key was found, <c>false</c> otherwise*/
static bool tryFindKey(mdbSession_t* session, void* file, const uint32_t key, PagePointer_t* pagePointer) {
    if (null(session) || null(file)) return false;

    auto page = NEW(mdbIndexPage_t);
    if (null(page)) return false;

    let result = tryFindKeyInternal(session, file, page, key, pagePointer);

    FREE(&page)

    return result;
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
    if (tryWakeCache(session)) {
        if (tryFindKey(session, session->cacheFile, key, &pointer)) return isValidPointer(pointer);
        if (session->cacheIsComplete) return false;
    }

    if (!tryWakeIndex(session)) {
        return false;
    }

    return tryFindKey(session, session->indexFile, key, &pointer);
}


/** Check index to see if the given key has data stored
 * @param session a valid MicroDb session (with Type name)
 * @param key a key to look up
 * @param offset offset into document data to start reading
 * @param buffer buffer to write document data into
 * @param bufferSize maximum number of bytes to read
 * @returns number of bytes read, or <c>-1</c> on error or document not found.
 */
size_t mdb_read(const mdbSession_t* session, uint32_t key, size_t offset, char* buffer, size_t bufferSize) {
    return -1;
}

/** Write a document, deleting any existing data
 * @param session a valid MicroDb session (with Type name)
 * @param key a key to write data for
 * @param buffer buffer to read document data from
 * @param size number of bytes to write into database
 * @returns <c>true</c> if the key is stored, <c>false</c> if not stored or if there is an error
 */
bool mdb_overwrite(const mdbSession_t* session, uint32_t key, const char* buffer, size_t size) {
    return false;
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
bool mdb_append(const mdbSession_t* session, uint32_t key, const char* buffer, size_t size) {
    return false;
}

/** Delete a key and its data, if present
 * @param session a valid MicroDb session (with Type name)
 * @param key a key to delete
 * @returns <c>true</c> if the key is removed, <c>false</c> if not present or if there is an error
 */
bool mdb_delete(const mdbSession_t* session, uint32_t key) {
    return false;
}
#pragma endregion "Public functions"
