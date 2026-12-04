#pragma once
#ifndef MICRODB_MDB_UTIL_H
#define MICRODB_MDB_UTIL_H

// //////////////////// //
// SYSTEM CONFIGURATION //
// //////////////////// //

/** Allocate a new structure, returning pointer */
#define NEW(type) (static_cast<type *>(malloc(sizeof(type))));
/** Free a structure created with <c>NEW</c>, and clear the pointer. Call as <c>FREE(&myPtr)</c> */
#define FREE(hndl) if(hndl != nullptr){free(*hndl); *hndl = nullptr;}
#define null(ptr) (nullptr == ptr)

// //////////////////// //
// SIZE HELPERS         //
// //////////////////// //

/** a count of kilobytes expressed in bytes */
#define KILOBYTES * 1024
/** a count of megabytes expressed in bytes */
#define MEGABYTES * 1048576
/** a count of gigabytes expressed in bytes */
#define GIGABYTES * 1073741824LL


#endif //MICRODB_MDB_UTIL_H
