#include "gtest/gtest.h"
#include "library.h"
#include "mdb_util.h"


TEST(InitialTests, Create_with_empty_config_fails) {
    auto session = mdb_createOrOpen("TEST", nullptr);
    EXPECT_EQ(nullptr, session);
}

TEST(InitialTests, Invalid_configuration_fails) {
    auto session = mdb_configure(0, 0);
    EXPECT_EQ(nullptr, session);
}

TEST(InitialTests, Invalid_storage_name_fails) {
    auto session1 = mdb_createOrOpen(":no ", nullptr);
    EXPECT_EQ(nullptr, session1);

    auto session2 = mdb_createOrOpen("\\/!!", nullptr);
    EXPECT_EQ(nullptr, session2);
}

TEST(InitialTests, Can_open_a_new_session) {
    auto config = mdb_configure(8 MEGABYTES, 4 GIGABYTES);
    auto session = mdb_createOrOpen("TEST", config);

    EXPECT_NE(nullptr, session);
}