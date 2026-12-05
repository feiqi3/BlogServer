cmake_minimum_required(VERSION 3.16)
project(AsyncTestCompatibility LANGUAGES C CXX)
enable_testing()
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../FeiLib/Tests/AsyncTest" feilib)
