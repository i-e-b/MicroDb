// ReSharper disable CppLocalVariableMayBeConst
// ReSharper disable CppParameterMayBeConst
#include "gtest/gtest.h"
#include "library.h"
#include "mdb_util.h"

#pragma region "Fakes"
// ReSharper disable CppParameterNeverUsed
static void* fakeOpen(const char* filename) {
    return calloc(1, 1 MEGABYTES);
}
static void fakeClose(void** file) {
    free(*file);
    *file = nullptr;
}
static int32_t fakeRead(void* file, uint32_t position, uint8_t* buffer, int32_t bufLength) {
    if (position > 512 KILOBYTES) return -1;
    auto source = static_cast<uint8_t*>(file);
    uint32_t j = position;
    for (uint32_t i = 0; i < bufLength; ++i) {
        buffer[j++] = source[i];
    }
    return bufLength;
}
static int32_t fakeWrite(void* file, uint32_t position, const uint8_t* buffer, int32_t bufLength) {
    auto target = static_cast<uint8_t*>(file);
    uint32_t j = position;
    for (uint32_t i = 0; i < bufLength; ++i) {
        target[j++] = buffer[i];
    }
    return bufLength;
}
// ReSharper restore CppParameterNeverUsed
#pragma endregion "Fakes"

TEST(InitialTests, Can_write_a_small_document) {
    LOG("Alloc Balance: %d", Debug_AllocationBalance)

    auto cache = mdb_configure(10 KILOBYTES, fakeOpen, fakeClose, fakeRead, fakeWrite);
    auto store = mdb_configure(100 KILOBYTES, fakeOpen, fakeClose, fakeRead, fakeWrite);

    auto session = mdb_createOrOpen("TEST", cache, store);
    LOG("Alloc Balance: %d", Debug_AllocationBalance)
    GTEST_ASSERT_NE(nullptr, session);

    auto found = mdb_exists(session, 0xDEADFACE);
    LOG("Alloc Balance: %d", Debug_AllocationBalance)
    GTEST_ASSERT_EQ(false, found);

    auto wrote = mdb_overwrite(session, 0xDEADFACE, "This is my data!", 16);
    LOG("Alloc Balance: %d", Debug_AllocationBalance)
    GTEST_ASSERT_EQ(true, wrote);

    found = mdb_exists(session, 0xDEADFACE);
    LOG("Alloc Balance: %d", Debug_AllocationBalance)
    GTEST_ASSERT_EQ(true, found);

    mdb_freeConfig(&cache);
    mdb_freeConfig(&store);
    mdb_freeSession(&session);

    LOG("Alloc Balance: %d\n", Debug_AllocationBalance)

    GTEST_ASSERT_EQ(0, Debug_AllocationBalance);
}