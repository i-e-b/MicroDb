#include "library.h"

#include <cstdlib>

#include "mdb_util.h"

/** Shorthand for <c>const auto</c> */
#define let const auto

typedef struct mdbConfig_t {
    size_t cacheSize; //!< maximum size for index cache. This can be zero if only using permanent storage
    size_t storeSize; //!< maximum size for permanent storage. This must be non-zero.
} mdbConfig_t;

typedef struct mdbSession_t {
} mdbSession_t;

constexpr size_t MinimumStorageSize = 1024 + 1024 + 32; // One page in each file

/** Create a storage and cache configuration for MicroDb.
 * This can be used for multiple sessions and type names.
 * @param cacheSize maximum size for index cache. This can be zero if only using permanent storage
 * @param storeSize maximum size for permanent storage. This must be non-zero.
 * @returns pointer to configuration object, or <c>nullptr</c> if configuration failed.
 */
mdbConfig_t* mdb_configure(const size_t cacheSize, const size_t storeSize /* TODO: function ptrs for both as needed*/) {
    if (cacheSize > storeSize) return nullptr;
    if (storeSize < MinimumStorageSize) return nullptr;

    let result = NEW(mdbConfig_t);
    if (null(result)) return nullptr;

    result->cacheSize = cacheSize;
    result->storeSize = storeSize;
    return result;
}

/** Release configuration object */
void mdb_freeConfig(mdbConfig_t** config) {
    FREE(config)
}

/** Try to open a database session, creating the database if required */
mdbSession_t* mdb_createOrOpen(const char typeName[4], mdbConfig_t* configuration) {
    return nullptr;
}

/*
 * 1 sdCardOpenFileReadWrite("/sdcard/a_test.sdb");
 *     fopen(fileName, "rb+");
 *     clearerr(file);
 *     ferror(file);
 * 2 fileReadIntoBuffer(file, buf, bufSize);
 *     ferror(file);
 *     fgetc(file);
 * 3 putc(int, file);
 * 4 fseek(fptr, offset, pos);
 *     rewind(file);
 * 5 fflush(file);
 * 6 sdCardCloseFile(&file);
 *     clearerr(file);
 *     fflush(file);
 *     fclose(file);
 */
