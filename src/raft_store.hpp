#pragma once

#include <sqlite3.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>

struct ElectionState {
    std::int64_t currentTerm = 0;
    std::optional<int> votedFor;
};

// One connection per node. Serialize access with the node's state transitions.
class RaftStore {
public:
    explicit RaftStore(const std::filesystem::path& databasePath);

    ElectionState loadElectionState() const;
    void saveElectionState(const ElectionState& state);

private:
    void saveElectionStateOnce(const ElectionState& state);

    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db{nullptr, sqlite3_close};
};
