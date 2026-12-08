// ReSharper disable CppLocalVariableMayBeConst
#include "gtest/gtest.h"
#include "library.h"
#include "mdb_util.h"

#pragma region "Fakes"
// ReSharper disable CppParameterNeverUsed
static int32_t fakeSize(void* file){return 0;}
static void* fakeOpen(const char* filename) { return nullptr; }
static void fakeClose(void** file) { }
static int32_t fakeRead(void* file, uint32_t position, uint8_t* buffer, int32_t bufLength) { return -1; }
static int32_t fakeWrite(void* file, uint32_t position, const uint8_t* buffer, int32_t bufLength) { return -1; }
// ReSharper restore CppParameterNeverUsed
#pragma endregion "Fakes"

TEST(InitialTests, Create_with_empty_config_fails) {
    auto session = mdb_createOrOpen("TEST", nullptr, nullptr);
    GTEST_ASSERT_EQ(nullptr, session);
}

TEST(InitialTests, Invalid_configuration_fails) {
    auto session = mdb_configure(0, nullptr, nullptr, nullptr, nullptr, nullptr);
    GTEST_ASSERT_EQ(nullptr, session);
}

TEST(InitialTests, Invalid_storage_name_fails) {
    auto store = mdb_configure(2 GIGABYTES, fakeOpen, fakeClose, fakeSize, fakeRead, fakeWrite);

    auto session1 = mdb_createOrOpen(":no ", nullptr, store);
    GTEST_ASSERT_EQ(nullptr, session1);

    auto session2 = mdb_createOrOpen("\\/!!", nullptr, store);
    GTEST_ASSERT_EQ(nullptr, session2);
}

TEST(InitialTests, Can_open_a_new_session) {
    auto cache = mdb_configure(8 MEGABYTES, fakeOpen, fakeClose, fakeSize, fakeRead, fakeWrite);
    auto store = mdb_configure(2 GIGABYTES, fakeOpen, fakeClose, fakeSize, fakeRead, fakeWrite);

    auto session = mdb_createOrOpen("TEST", cache, store);

    EXPECT_NE(nullptr, session);

    mdb_freeConfig(&cache);
    mdb_freeConfig(&store);
    mdb_freeSession(&session);
}

TEST(InitialTests, Cache_configuration_is_optional) {
    auto store = mdb_configure(2 GIGABYTES, fakeOpen, fakeClose, fakeSize, fakeRead, fakeWrite);

    auto session = mdb_createOrOpen("TEST", nullptr, store);

    EXPECT_NE(nullptr, session);

    mdb_freeConfig(&store);
    mdb_freeSession(&session);
}