#include "raft_store.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

int main() {
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir = fs::temp_directory_path() / ("raft-store-" + std::to_string(stamp));
    if (!fs::create_directory(dir)) {
        std::cerr << "Could not create test directory " << dir << '\n';
        return EXIT_FAILURE;
    }

    const auto path = dir / "raft.db";
    const ElectionState saved{.currentTerm = 5, .votedFor = 1};
    {
        RaftStore store(path);
        store.saveElectionState(saved);
    } // Destroy the store and close its SQLite connection before reopening the file.

    ElectionState recovered;
    {
        RaftStore reopened(path);
        recovered = reopened.loadElectionState();
    }
    fs::remove(path);
    fs::remove(dir);

    if (recovered.currentTerm != saved.currentTerm || recovered.votedFor != saved.votedFor) {
        std::cerr << "Expected term 5 and vote for node 1 after reopening, got term "
                  << recovered.currentTerm << " and vote "
                  << (recovered.votedFor ? std::to_string(*recovered.votedFor) : "none") << '\n';
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
