#pragma once
#ifndef MICRODB_MDB_CONFIG_H
#define MICRODB_MDB_CONFIG_H

#include <stdint.h>

/*
 * Function pointer definitions for configuring MicroDb
 */

/** Open a file for read and write, creating if required.
 * @param filename name of file to open (will always be 8+3 format in uppercase. No path is given)
 * @returns Pointer to file type (can be <c>FILE*</c> or custom). Return <c>nullptr</c> on error.
 *
 * @remark Implementation is responsible for file paths
 */
typedef void* (*mdb_OpenFile_t)(const char* filename);

/** Close a file
 * @param file pointer to file type as returned by <c>mdb_OpenFile</c>
 *
 * @remark Implementation should set <c>*file = nullptr</c> after closing
 */
typedef void (*mdb_CloseFile_t)(void** file);


/** Read the size of a file, in bytes
 * @param file pointer to file type as returned by <c>mdb_OpenFile</c>
 *
 * @remark MicroDb will grow files by multiples of the page size (64 bytes or 1020 bytes)
 */
typedef int32_t (*mdb_FileSize_t)(void* file);

/**
 * Read data from a file.
 *
 * @param file file type as returned by <c>mdb_OpenFile</c>
 * @param position offset from start of file where reading should start
 * @param buffer buffer to write into
 * @param bufLength maximum number of bytes to read (must be LTE buffer size)
 * @returns actual number of bytes read. Gives <c>-1</c> on error.
 *
 * @remark MicroDb will normally read a whole page at a time (64 bytes or 1020 bytes)
 */
typedef int32_t (*mdb_Read_t)(void* file, uint32_t position, uint8_t* buffer, int32_t bufLength);

/**
 * Write data to a file. File <b>MUST</b> be flushed before returning.
 *
 * @param file file type as returned by <c>mdb_OpenFile</c>
 * @param position offset from start of file where writing should start
 * @param buffer buffer to write to file
 * @param bufLength number of bytes to write (must be LTE buffer size)
 * @returns actual number of bytes written. Gives <c>-1</c> on error.
 *
 * @remark MicroDb will often write single bytes, so you might want to have an optimised case for this.
 */
typedef int32_t (*mdb_Write_t)(void* file, uint32_t position, const uint8_t* buffer, int32_t bufLength);

#endif //MICRODB_MDB_CONFIG_H
