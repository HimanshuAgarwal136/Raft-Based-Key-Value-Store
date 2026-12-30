#pragma once

#include "raft_store.hpp"

#include <chrono>
#include <cstdint>
#include <unordered_set>

enum class Role {
    Follower,
    Candidate,
    Leader
};

struct RequestVoteRequest {
    int candidateId;
    std::int64_t term;
};

struct RequestVoteReply {
    std::int64_t term;
    bool voteGranted;
};

class RaftNode {
public:
    explicit RaftNode(int id, RaftStore& store);

    RequestVoteReply handleRequestVote(const RequestVoteRequest& request);

private:
    RaftStore& store;
    int id;
    Role role = Role::Follower;
    ElectionState state;
    std::unordered_set<int> votesReceived;
    std::chrono::steady_clock::time_point electionDeadline;
    std::chrono::steady_clock::time_point heartbeatDeadline;
};
