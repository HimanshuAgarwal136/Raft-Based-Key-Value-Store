cmake_minimum_required(VERSION 3.20)
project(RaftKeyValueStore LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(tomlplusplus CONFIG REQUIRED)
find_package(SQLite3 3.37 REQUIRED)
find_package(Threads REQUIRED)
find_package(Protobuf REQUIRED)
find_package(gRPC CONFIG REQUIRED)

add_custom_command(
    OUTPUT raft.pb.cc raft.pb.h raft.grpc.pb.cc raft.grpc.pb.h
    COMMAND protobuf::protoc
    ARGS --proto_path=${CMAKE_CURRENT_SOURCE_DIR}/src
         --cpp_out=${CMAKE_CURRENT_BINARY_DIR}
         --grpc_out=${CMAKE_CURRENT_BINARY_DIR}
         --plugin=protoc-gen-grpc=$<TARGET_FILE:gRPC::grpc_cpp_plugin>
         ${CMAKE_CURRENT_SOURCE_DIR}/src/raft.proto
    DEPENDS src/raft.proto protobuf::protoc gRPC::grpc_cpp_plugin
    VERBATIM
)

add_library(raft_proto raft.pb.cc raft.grpc.pb.cc)
target_include_directories(raft_proto PUBLIC ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(raft_proto PUBLIC protobuf::libprotobuf gRPC::grpc++)

add_library(raft_store src/raft_store.cpp)
target_include_directories(raft_store PUBLIC src)
target_link_libraries(raft_store PUBLIC SQLite::SQLite3)

add_library(raft_node src/raft_node.cpp src/raft_event_loop.cpp)
target_link_libraries(raft_node PUBLIC raft_store Threads::Threads)

add_library(cluster_config src/cluster_config.cpp)
target_include_directories(cluster_config PUBLIC src)
target_link_libraries(cluster_config PRIVATE tomlplusplus::tomlplusplus)

add_library(raft_transport src/grpc_peer_client.cpp src/peer_service.cpp)
target_link_libraries(raft_transport PUBLIC raft_node raft_proto)

add_executable(raft_server src/raft_server.cpp)
target_link_libraries(raft_server PRIVATE raft_transport cluster_config)

add_executable(raft_config_check src/config_check.cpp)
target_link_libraries(raft_config_check PRIVATE cluster_config)

include(CTest)
if(BUILD_TESTING)
    add_executable(cluster_config_test tests/cluster_config_test.cpp)
    target_link_libraries(cluster_config_test PRIVATE cluster_config)
    add_test(NAME cluster_config COMMAND cluster_config_test)

    add_executable(raft_election_test tests/raft_node_test.cpp)
    target_link_libraries(raft_election_test PRIVATE raft_node)
endif()
