#include "cluster_config.hpp"

#include <toml++/toml.hpp>

#include <cstdint>
#include <sstream>
#include <stdexcept>

namespace {
toml::table readConfigFile(const std::filesystem::path& path) {
    try {
        return toml::parse_file(path.string());
    } catch (const toml::parse_error& error) {
        std::ostringstream message;
        message << "Cannot load " << path << ": " << error;
        throw std::runtime_error(message.str());
    }
}

std::chrono::milliseconds readDuration(const toml::table& timing, const char* key) {
    auto value = timing[key].value_exact<std::int64_t>();
    if (!value || *value <= 0) {
        throw std::runtime_error(std::string("Expected a positive integer for timing.") + key);
    }
    return std::chrono::milliseconds{*value};
}
} // namespace

ClusterConfig loadClusterConfig(const std::filesystem::path& path) {
    const auto file = readConfigFile(path);
    const auto* nodes = file["nodes"].as_table();
    if (!nodes || nodes->size() != 3) {
        throw std::runtime_error("Expected [nodes] with exactly the IDs 1, 2 and 3");
    }

    ClusterConfig config{};
    for (int id = 1; id <= 3; ++id) {
        const auto key = std::to_string(id);
        const auto* address = (*nodes)[key].as_string();
        if (!address || address->get().empty()) {
            throw std::runtime_error("Expected a nonempty address string for nodes." + key);
        }
        config.nodes[id - 1] = {id, address->get()};
    }

    const auto& [first, second, third] = config.nodes;
    if (first.address == second.address || first.address == third.address ||
        second.address == third.address) {
        throw std::runtime_error("Each node must have a distinct address");
    }

    const auto* timing = file["timing"].as_table();
    if (!timing) {
        throw std::runtime_error("Expected a [timing] table");
    }
    config.heartbeatInterval = readDuration(*timing, "heartbeat_interval_ms");
    config.electionTimeoutMin = readDuration(*timing, "election_timeout_min_ms");
    config.electionTimeoutMax = readDuration(*timing, "election_timeout_max_ms");
    if (config.heartbeatInterval >= config.electionTimeoutMin ||
        config.electionTimeoutMin >= config.electionTimeoutMax) {
        throw std::runtime_error(
            "Expected heartbeat_interval_ms < election_timeout_min_ms < election_timeout_max_ms");
    }
    return config;
}
