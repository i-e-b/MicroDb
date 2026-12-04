#pragma once
#ifndef MicroDb_H
#define MicroDb_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

typedef struct mdbConfig_t mdbConfig_t;
typedef struct mdbSession_t mdbSession_t;

/** Create a storage and cache configuration for MicroDb.
 * This can be used for multiple sessions and type names.
 * @param cacheSize maximum size for index cache. This can be zero if only using permanent storage
 * @param storeSize maximum size for permanent storage. This must be non-zero.
 * @returns pointer to configuration object, or <c>nullptr</c> if configuration failed.
 */
mdbConfig_t* mdb_configure(size_t cacheSize, size_t storeSize/* TODO: function ptrs for both as needed*/);

/** Release configuration object */
void mdb_freeConfig(mdbConfig_t** config);

/** Try to open a database session, creating the database if required
 * @param typeName type name to be stored. Case insensitive alpha-numeric 4 character code. Must not contain spaces.
 * @param configuration storage configuration as created by <c>mdb_configure()</c>
 * @returns pointer to session object, or <c>nullptr</c> on failure.
 */
mdbSession_t* mdb_createOrOpen(const char typeName[4], mdbConfig_t* configuration);

#ifdef __cplusplus
}
#endif
#endif

