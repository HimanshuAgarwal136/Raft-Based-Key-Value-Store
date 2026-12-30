#pragma once

#include "raft_store.hpp"

#include <chrono>
#include <unordered_set>

enum class Role {
    Follower,
    Candidate,
    Leader
};

class RaftNode {
public:
    explicit RaftNode(int id, RaftStore& store);

private:
    RaftStore& store;
    int id;
    Role role = Role::Follower;
    ElectionState state;
    std::unordered_set<int> votesReceived;
    std::chrono::steady_clock::time_point electionDeadline;
    std::chrono::steady_clock::time_point heartbeatDeadline;
};
