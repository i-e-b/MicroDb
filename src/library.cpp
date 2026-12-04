#include "library.h"

#include <cstdlib>

#include "mdb_util.h"

/** Shorthand for <c>const auto</c> */
#define let const auto

#pragma region "Flags and masks"

constexpr uint32_t InvalidLinkMarker = 0xFF000000; //!< Marker for invalid links
constexpr uint32_t LinkPointerMask   = 0x00FFffFF; //!< Mask for link pointer (16 million page limit)
constexpr uint8_t FirstPageMarker = 0xE0; //!< Marker for first page in document (<c>mdbDataFirstPage_t</c>)
constexpr uint8_t PageLengthMask = 0x1F; //!< Mask for length of data in page

#pragma endregion "Flags and masks"

#pragma region "Type layouts"

// ReSharper disable CppUseInternalLinkage

/** Storage configuration object (for cache and storage) */
typedef struct mdbConfig_t {
    size_t sizeLimit; //!< maximum size for all data. This can be zero for cache.
    mdb_OpenFile open; //!< function to create/open a file
    mdb_CloseFile close; //!< function to close files
    mdb_Read read; //!< function to read data
    mdb_Write write; //!< function to write data
} mdbConfig_t;

/** Active session object */
typedef struct mdbSession_t {
    char typeName[4]; //!< Name of type being stored

    mdbConfig_t* cache; //!< [Optional] cache configuration
    mdbConfig_t* store; //!< Storage configuration

    void* cacheFile; //!< open cache file, or <c>nullptr</c> if not open
    void* indexFile; //!< open storage index file, or <c>nullptr</c> if not open
    void* freeFile; //!< open storage free-list file, or <c>nullptr</c> if not open
    void* dataFile; //!< open storage data file, or <c>nullptr</c> if not open
} mdbSession_t;

typedef uint32_t PagePointer_t;
typedef uint32_t Crc32_t;

/** Entry from index B-tree */
typedef struct mdbBTreeEntry_t {
    uint32_t Key; //!< Key value
    PagePointer_t Link; //!< Page pointer into data file
} mdbBTreeEntry_t;

/** Structure of an index page */
typedef struct mdbIndexPage_t {
    PagePointer_t L1; //!< First link (used if valid)
    PagePointer_t L2; //!< Second list (used if valid AND L1 is not valid)
    mdbBTreeEntry_t Data[126]; //!< B-tree page
    Crc32_t CRC32; //!< checksum of entire page
} mdbIndexPage_t;

/** Structure of an free-list page */
typedef struct mdbFreePage_t {
    PagePointer_t L1; //!< First link (used if valid)
    PagePointer_t L2; //!< Second list (used if valid AND L1 is not valid)
    PagePointer_t Pages[252]; //!< List of free pages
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
    PagePointer_t L1; //!< First link (used if valid)
    PagePointer_t L2; //!< Second list (used if valid AND L1 is not valid)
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
    const mdb_OpenFile open, const mdb_CloseFile close,
    const mdb_Read read, const mdb_Write write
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


constexpr int CaseSwitch = 'a' - 'A';

static bool normaliseName(const char* type_name, char str[4]) {
    for (int i = 0; i < 4; ++i) {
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

    result->cache = cache;
    result->store = store;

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

#pragma region "Internal functions"
#pragma endregion "Internal functions"

#pragma region "Public functions"
#pragma endregion "Public functions"
