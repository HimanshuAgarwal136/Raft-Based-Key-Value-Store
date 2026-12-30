#pragma once

#include <chrono>
#include <filesystem>
#include <string>

struct NodeConfig {
    int id;
    std::string address;
};

struct ClusterConfig {
    std::chrono::milliseconds heartbeatInterval;
    std::chrono::milliseconds electionTimeoutMin;
    std::chrono::milliseconds electionTimeoutMax;
    NodeConfig nodes[3];
};

ClusterConfig loadClusterConfig(const std::filesystem::path& path);
