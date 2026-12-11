#pragma once
#ifndef MICRODB_MDB_UTIL_H
#define MICRODB_MDB_UTIL_H

#include <stdio.h>

// //////////////////// //
// SYSTEM CONFIGURATION //
// //////////////////// //

/** Write internal logs */
#define mLOG(...) { fprintf(stdout, "\n%s: ", __FUNCTION__); fprintf(stdout, __VA_ARGS__); fflush(stdout); }
/* To disable logging, define as:

#define mLOG(...) { }

*/

// NEW/FREE matching tests
inline int32_t Debug_AllocationBalance = 0;

/** Allocate a new structure, returning pointer */
#define NEW(type) (Debug_AllocationBalance++, static_cast<type *>(calloc(1, sizeof(type))));

/** Allocate an array, returning pointer */
#define ALLOC(type, count) (Debug_AllocationBalance++, static_cast<type *>(calloc(count, sizeof(type))));

/** Free a structure created with <c>NEW()</c> or <c>ALLOC()</c>, and clear the pointer. Call as <c>FREE(&myPtr)</c> */
#define FREE(handle) if(handle != nullptr){Debug_AllocationBalance--; free(*handle); *handle = nullptr;}

/** Test pointer for null value */
#define null(ptr) (nullptr == ptr)

/* For ESP32, `null()` can be replaced with a stronger version:

static const void* const MIN_MEM_PTR = reinterpret_cast<void *>(0x3F00'0000);
static const void* const MAX_MEM_PTR = reinterpret_cast<void *>(0x6FFF'FFFF);
#define null(ptr) (((void*)(ptr) < MIN_MEM_PTR) || ((void*)(ptr) > MAX_MEM_PTR))

*/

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
