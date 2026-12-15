cmake_minimum_required(VERSION 3.14)
project(LimitOrderBook CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_library(order_book STATIC order_book.cpp)
target_include_directories(order_book PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

add_executable(lob_demo main.cpp)
target_link_libraries(lob_demo PRIVATE order_book)

add_executable(lob_benchmark benchmark.cpp)
target_link_libraries(lob_benchmark PRIVATE order_book)

add_executable(lob_preflight_benchmark benchmarks/preflight_clone_vs_replay.cpp)
target_link_libraries(lob_preflight_benchmark PRIVATE order_book)

add_executable(lob_mixed_benchmark benchmarks/mixed_workload.cpp)
target_link_libraries(lob_mixed_benchmark PRIVATE order_book)

# ---- tests (GoogleTest) ----
include(FetchContent)
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.zip
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

enable_testing()
add_executable(order_book_tests tests/order_book_test.cpp)
target_link_libraries(order_book_tests PRIVATE order_book GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(order_book_tests)

# POSIX journal and recovery tests; the journal uses open/pread/pwrite/fsync.
if(UNIX)
  add_executable(lob_durable_batch_demo examples/durable_batch_demo.cpp)
  target_link_libraries(lob_durable_batch_demo PRIVATE order_book)

  add_executable(lob_integrated_batch_benchmark benchmarks/integrated_batch_workload.cpp)
  target_link_libraries(lob_integrated_batch_benchmark PRIVATE order_book)

  add_executable(lob_group_fsync_benchmark benchmarks/group_fsync.cpp)
  target_link_libraries(lob_group_fsync_benchmark PRIVATE order_book)

  add_executable(lob_journal_benchmark benchmarks/journal_overhead.cpp)
  target_link_libraries(lob_journal_benchmark PRIVATE order_book)

  add_executable(integrated_trade_trace_audit_tests tests/integrated_trade_trace_audit_test.cpp)
  target_link_libraries(integrated_trade_trace_audit_tests PRIVATE order_book GTest::gtest_main)
  gtest_discover_tests(integrated_trade_trace_audit_tests)

  add_executable(batch_retry_tests tests/batch_retry_test.cpp)
  target_link_libraries(batch_retry_tests PRIVATE order_book GTest::gtest_main)
  gtest_discover_tests(batch_retry_tests)

  add_executable(journaled_batch_order_book_tests tests/journaled_batch_order_book_test.cpp)
  target_link_libraries(journaled_batch_order_book_tests PRIVATE order_book GTest::gtest_main)
  gtest_discover_tests(journaled_batch_order_book_tests)

  add_executable(batch_failure_matrix_tests tests/batch_failure_matrix_test.cpp)
  target_link_libraries(batch_failure_matrix_tests PRIVATE order_book GTest::gtest_main)
  gtest_discover_tests(batch_failure_matrix_tests)

  add_executable(committed_batch_journal_tests tests/committed_batch_journal_test.cpp)
  target_link_libraries(committed_batch_journal_tests PRIVATE order_book GTest::gtest_main)
  gtest_discover_tests(committed_batch_journal_tests)

  add_executable(durable_command_log_tests tests/durable_command_log_test.cpp)
  target_link_libraries(durable_command_log_tests PRIVATE order_book GTest::gtest_main)
  gtest_discover_tests(durable_command_log_tests)

  add_executable(journaled_order_book_tests tests/journaled_order_book_test.cpp)
  target_link_libraries(journaled_order_book_tests PRIVATE order_book GTest::gtest_main)
  gtest_discover_tests(journaled_order_book_tests)
endif()
