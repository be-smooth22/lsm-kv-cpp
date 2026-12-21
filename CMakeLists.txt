cmake_minimum_required(VERSION 3.20)
project(lsmkv CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
add_compile_options(-Wall -Wextra -Wno-unused-parameter)

add_library(lsm STATIC
  src/crc32c.cc src/posix_fs.cc src/mock_fs.cc src/memtable.cc src/write_batch.cc src/log.cc
  src/bloom.cc src/block.cc src/block_cache.cc src/rate_limiter.cc src/table.cc src/filename.cc
  src/table_cache.cc src/merging_iterator.cc src/version.cc src/db_iter.cc src/db_impl.cc
  src/fuzz/powercut_fuzzer.cc)
target_include_directories(lsm PUBLIC include PRIVATE src)
find_package(Threads REQUIRED)
target_link_libraries(lsm PUBLIC Threads::Threads)

add_executable(db_bench tools/db_bench.cc)
target_link_libraries(db_bench lsm)
add_executable(lsm_cli tools/lsm_cli.cc)
target_link_libraries(lsm_cli lsm)
add_executable(fuzz_powercut tools/fuzz_powercut.cc)
target_link_libraries(fuzz_powercut lsm)
target_include_directories(fuzz_powercut PRIVATE src)

option(LSM_BUILD_TESTS "build googletest unit tests" ON)
if(LSM_BUILD_TESTS)
  list(APPEND CMAKE_PREFIX_PATH /opt/homebrew/opt/googletest)
  find_package(GTest)
  if(GTest_FOUND)
    enable_testing()
    file(GLOB TEST_SRCS tests/*_test.cc)
    add_executable(lsm_tests ${TEST_SRCS})
    target_link_libraries(lsm_tests lsm GTest::gtest GTest::gtest_main)
    target_include_directories(lsm_tests PRIVATE src)
    add_test(NAME lsm_tests COMMAND lsm_tests)
  else()
    message(WARNING "googletest not found; tests disabled")
  endif()
endif()
