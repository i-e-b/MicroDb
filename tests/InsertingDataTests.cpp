// ReSharper disable CppLocalVariableMayBeConst
// ReSharper disable CppParameterMayBeConst
#include "gtest/gtest.h"
#include "library.h"
#include "mdb_util.h"

#pragma region "Fakes"
// Use a memory region as files.
// First 4 bytes are 'length' of the virtual file (expanded during write)

// ReSharper disable CppParameterNeverUsed
static int32_t fakeSize(void* file) {
    if (file == nullptr) return -1;
    auto source = static_cast<uint8_t*>(file);

    return
        (source[0] << 24) +
        (source[1] << 16) +
        (source[2] << 8) +
        (source[3] << 0);
}
static void* fakeOpen(const char* filename) {
    return calloc(1, 1 MEGABYTES);
}
static void fakeClose(void** file) {
    free(*file);
    *file = nullptr;
}
static int32_t fakeRead(void* file, uint32_t position, uint8_t* buffer, int32_t bufLength) {
    auto size = fakeSize(file);

    if (position > 512 KILOBYTES || position > size) return -1;
    auto source = static_cast<uint8_t*>(file);

    uint32_t j = position + 4;
    for (int32_t i = 0; i < bufLength; ++i) {
        if (j >= size) return i; // end of virtual file
        buffer[i] = source[j++];
    }
    return bufLength;
}
static int32_t fakeWrite(void* file, uint32_t position, const uint8_t* buffer, int32_t bufLength) {
    auto size = fakeSize(file);

    auto target = static_cast<uint8_t*>(file);
    uint32_t j = position + 4;
    for (int32_t i = 0; i < bufLength; ++i) {
        if (j > 512 KILOBYTES) return i;
        target[j++] = buffer[i];

        // update virtual size
        if (j > size) {
            target[0] = (j >> 24) & 0xFF;
            target[1] = (j >> 16) & 0xFF;
            target[2] = (j >> 8) & 0xFF;
            target[3] = (j >> 0) & 0xFF;
        }
    }
    return bufLength;
}
// ReSharper restore CppParameterNeverUsed
#pragma endregion "Fakes"


TEST(InitialTests, Can_write_a_small_document) {
    mLOG("Alloc Balance: %d", Debug_AllocationBalance)

    auto cache = mdb_configure(10 KILOBYTES, fakeOpen, fakeClose, fakeSize, fakeRead, fakeWrite);
    auto store = mdb_configure(100 KILOBYTES, fakeOpen, fakeClose, fakeSize, fakeRead, fakeWrite);

    auto session = mdb_createOrOpen("TEST", cache, store);
    mLOG("(1) Alloc Balance: %d", Debug_AllocationBalance)
    GTEST_ASSERT_NE(nullptr, session);

    auto found = mdb_exists(session, 0xDEADFACE);
    mLOG("(2) Alloc Balance: %d", Debug_AllocationBalance)
    GTEST_ASSERT_EQ(false, found);

    auto wrote = mdb_overwrite(session, 0xDEADFACE, "This is my data!", 16);
    mLOG("(3) Alloc Balance: %d", Debug_AllocationBalance)
    GTEST_ASSERT_EQ(true, wrote);

    found = mdb_exists(session, 0xDEADFACE);
    mLOG("(4) Alloc Balance: %d", Debug_AllocationBalance)
    GTEST_ASSERT_EQ(true, found);

    mdb_freeConfig(&cache);
    mdb_freeConfig(&store);
    mdb_freeSession(&session);

    mLOG("Alloc Balance: %d\n", Debug_AllocationBalance)

    GTEST_ASSERT_EQ(0, Debug_AllocationBalance);
}