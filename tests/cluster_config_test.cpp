#include "cluster_config.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;

const std::string validConfig = R"(
[nodes]
3 = "localhost:50053"
1 = "localhost:50051"
2 = "localhost:50052"

[timing]
heartbeat_interval_ms = 40
election_timeout_min_ms = 120
election_timeout_max_ms = 250
)";

void writeConfig(const fs::path& path, const std::string& contents) {
    std::ofstream file;
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.open(path);
    file << contents;
    file.close();
}

bool loadsValidConfig(const fs::path& path) {
    writeConfig(path, validConfig);
    const auto config = loadClusterConfig(path);
    for (int id = 1; id <= 3; ++id) {
        const auto& node = config.nodes[id - 1];
        if (node.id != id || node.address != "localhost:5005" + std::to_string(id)) {
            std::cerr << "Wrong ID or address for node " << id << '\n';
            return false;
        }
    }
    if (config.heartbeatInterval != 40ms || config.electionTimeoutMin != 120ms ||
        config.electionTimeoutMax != 250ms) {
        std::cerr << "Loaded durations differ from the file\n";
        return false;
    }
    return true;
}

bool rejectsConfig(const fs::path& path, std::string_view name, std::string_view expected) {
    try {
        loadClusterConfig(path);
    } catch (const std::runtime_error& error) {
        if (std::string_view(error.what()).find(expected) != std::string_view::npos) {
            return true;
        }
        std::cerr << name << ": unexpected error: " << error.what() << '\n';
        return false;
    }
    std::cerr << name << ": accepted invalid configuration\n";
    return false;
}

// Each case changes just one part of the valid document.
struct InvalidConfig {
    std::string name;
    std::string original;
    std::string replacement;
    std::string expectedError;
};
} // namespace

int main() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir = fs::temp_directory_path() / ("cluster-config-" + std::to_string(stamp));
    if (!fs::create_directory(dir)) {
        std::cerr << "Could not create test directory " << dir << '\n';
        return EXIT_FAILURE;
    }
    const auto path = dir / "raft.toml";

    int failures = !rejectsConfig(path, "missing file", "Cannot load");
    failures += !loadsValidConfig(path);

    const auto timingStart = validConfig.find("[timing]");
    const auto nodes = validConfig.substr(0, timingStart);
    const auto timing = validConfig.substr(timingStart);
    const InvalidConfig cases[] = {
        {"empty file", validConfig, "", "nodes"},
        {"malformed TOML", "[nodes]", "[nodes", "Cannot load"},
        {"duplicate ID", "3 =", "1 =", "Cannot load"},
        {"missing nodes", nodes, "", "nodes"},
        {"missing timing", timing, "", "timing"},
        {"wrong nodes type", nodes, "nodes = 3\n", "nodes"},
        {"wrong timing type", validConfig, "timing = 1\n" + nodes, "timing"},
        {"missing node", R"(2 = "localhost:50052")", "", "nodes"},
        {"extra node", "[nodes]", "[nodes]\n4 = \"localhost:50054\"", "nodes"},
        {"unexpected ID", "3 =", "4 =", "nodes.3"},
        {"empty address", "localhost:50051", "", "nodes.1"},
        {"non-string address", R"("localhost:50052")", "123", "nodes.2"},
        {"duplicate 1 and 2", "50052", "50051", "distinct"},
        {"duplicate 1 and 3", "50053", "50051", "distinct"},
        {"duplicate 2 and 3", "50053", "50052", "distinct"},
        {"missing heartbeat", "heartbeat_interval_ms = 40", "", "heartbeat_interval_ms"},
        {"missing minimum", "election_timeout_min_ms = 120", "", "election_timeout_min_ms"},
        {"missing maximum", "election_timeout_max_ms = 250", "", "election_timeout_max_ms"},
        {"zero heartbeat", "= 40", "= 0", "positive integer"},
        {"negative heartbeat", "= 40", "= -1", "positive integer"},
        {"zero minimum", "= 120", "= 0", "positive integer"},
        {"negative minimum", "= 120", "= -1", "positive integer"},
        {"zero maximum", "= 250", "= 0", "positive integer"},
        {"negative maximum", "= 250", "= -1", "positive integer"},
        {"fractional heartbeat", "= 40", "= 40.5", "positive integer"},
        {"string minimum", "= 120", "= \"120\"", "positive integer"},
        {"boolean maximum", "= 250", "= true", "positive integer"},
        {"heartbeat equals minimum", "= 40", "= 120", "heartbeat_interval_ms <"},
        {"heartbeat exceeds minimum", "= 40", "= 121", "heartbeat_interval_ms <"},
        {"minimum equals maximum", "= 120", "= 250", "election_timeout_min_ms <"},
        {"minimum exceeds maximum", "= 120", "= 251", "election_timeout_min_ms <"},
    };

    for (const auto& test : cases) {
        auto contents = validConfig;
        contents.replace(contents.find(test.original), test.original.size(), test.replacement);
        writeConfig(path, contents);
        failures += !rejectsConfig(path, test.name, test.expectedError);
    }
    fs::remove(path);
    fs::remove(dir);
    std::cout << "1 valid configuration, " << std::size(cases) + 1
              << " invalid configurations, " << failures << " failures\n";
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
