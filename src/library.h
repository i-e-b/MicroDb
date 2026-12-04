#pragma once
#ifndef MicroDb_H
#define MicroDb_H
#include "mdb_config_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

#pragma region "Setup and tear-down"

typedef struct mdbConfig_t mdbConfig_t;
typedef struct mdbSession_t mdbSession_t;

/** Create a storage/cache configuration for MicroDb.
 * This can be used for multiple sessions and type names.
 *
 * @param sizeLimit maximum size for all data. This can be zero for cache.
 * @param open function to create/open a file
 * @param close function to close files
 * @param read function to read data
 * @param write function to write data
 * @returns pointer to configuration object, or <c>nullptr</c> if configuration failed.
 *
 * @remark Release configuration object after closing sessions, using <c>mdb_freeConfig()</c>
 */
mdbConfig_t* mdb_configure(
    size_t sizeLimit,
    mdb_OpenFile open, mdb_CloseFile close,
    mdb_Read read, mdb_Write write
);

/** Release configuration object as created by <c>mdb_configure()</c> */
void mdb_freeConfig(mdbConfig_t** config);

/** Try to open a database session, creating the database if required
 * @param typeName type name to be stored. Case insensitive alpha-numeric 4 character code. Must not contain spaces.
 * @param cache [Optional] cache storage configuration as created by <c>mdb_configure()</c>
 * @param store [Required] permanent storage configuration as created by <c>mdb_configure()</c>
 * @returns pointer to session object, or <c>nullptr</c> on failure.
 *
 * @remark Release session object using <c>mdb_freeSession()</c>
 */
mdbSession_t* mdb_createOrOpen(const char typeName[4], mdbConfig_t* cache, mdbConfig_t* store);

/** Release a session as created by <c>mdb_createOrOpen()</c> */
void mdb_freeSession(mdbSession_t** session);

#pragma endregion "Setup and tear-down"

#pragma region "Querying"

/** Check index to see if the given key has data stored
 * @param session a valid MicroDb session (with Type name)
 * @param key a key to look up
 * @returns <c>true</c> if the key is stored, <c>false</c> if not stored or if there is an error
 */
bool mdb_exists(mdbSession_t* session, uint32_t key);


/** Check index to see if the given key has data stored
 * @param session a valid MicroDb session (with Type name)
 * @param key a key to look up
 * @returns <c>true</c> if the key is stored, <c>false</c> if not stored or if there is an error
 */
bool mdb_read(mdbSession_t* session, uint32_t key, int offset, char* buffer, size_t bufferSize);

bool mdb_overwrite();

bool mdb_append();

bool mdb_delete();

#pragma endregion "Querying"

#ifdef __cplusplus
}
#endif
#endif

