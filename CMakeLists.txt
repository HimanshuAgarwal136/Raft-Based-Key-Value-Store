cmake_minimum_required(VERSION 3.20)
project(RaftKeyValueStore LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(tomlplusplus CONFIG REQUIRED)
find_package(SQLite3 3.37 REQUIRED)

add_library(raft_store src/raft_store.cpp)
target_include_directories(raft_store PUBLIC src)
target_link_libraries(raft_store PUBLIC SQLite::SQLite3)

add_library(cluster_config src/cluster_config.cpp)
target_include_directories(cluster_config PUBLIC src)
target_link_libraries(cluster_config PRIVATE tomlplusplus::tomlplusplus)

add_executable(raft_config_check src/config_check.cpp)
target_link_libraries(raft_config_check PRIVATE cluster_config)

include(CTest)
if(BUILD_TESTING)
    add_executable(cluster_config_test tests/cluster_config_test.cpp)
    target_link_libraries(cluster_config_test PRIVATE cluster_config)
    add_test(NAME cluster_config COMMAND cluster_config_test)

    add_executable(raft_store_test tests/raft_store_test.cpp)
    target_link_libraries(raft_store_test PRIVATE raft_store)
    add_test(NAME raft_store COMMAND raft_store_test)
endif()
