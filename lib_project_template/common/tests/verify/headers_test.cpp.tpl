#if LCF_TEST_USE_MODULES
#include <gtest/gtest.h>
#include "library_under_test.h"
#else
#include "library_under_test.h"
#include <gtest/gtest.h>
#endif

TEST(PublicApi, Version) {
    EXPECT_EQ(lcf::@NAME@::version(), 1);
}
