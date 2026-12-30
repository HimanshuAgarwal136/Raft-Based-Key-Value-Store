#include "cluster_config.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <string_view>

int main(int argc, char* argv[]) {
    if (argc != 5 || std::string_view(argv[1]) != "--id" ||
        std::string_view(argv[3]) != "--config") {
        std::cerr << "Usage: raft_config_check --id <node-id> --config <path>\n";
        return EXIT_FAILURE;
    }

    try {
        const auto config = loadClusterConfig(argv[4]);
        for (const auto& node : config.nodes) {
            if (std::to_string(node.id) == argv[2]) {
                std::cout << "Node " << node.id << " configured at " << node.address << '\n';
                return EXIT_SUCCESS;
            }
        }
        std::cerr << "Unknown node ID: " << argv[2] << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    }
    return EXIT_FAILURE;
}
