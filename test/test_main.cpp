#include <gtest/gtest.h>
#include <iostream>

int main(int argc, char** argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    const int result{ RUN_ALL_TESTS() };
    if (testing::UnitTest::GetInstance()->test_to_run_count() == 0)
    {
        std::cerr << "No Google Tests matched the selection.\n";
        return 1;
    }
    return result;
}
