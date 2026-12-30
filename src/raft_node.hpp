#pragma once

#include "raft_store.hpp"

#include <chrono>
#include <cstdint>
#include <random>
#include <unordered_set>

struct ClusterConfig;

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
    explicit RaftNode(int id, RaftStore& store, const ClusterConfig& config);

    // Serialize calls with other node events. A storage error must stop the server.
    RequestVoteReply handleRequestVote(const RequestVoteRequest& request);

private:
    void resetElectionDeadline();

    RaftStore& store;
    int id;
    Role role = Role::Follower;
    ElectionState state;
    std::unordered_set<int> votesReceived;
    std::mt19937 randomEngine{std::random_device{}()};
    std::uniform_int_distribution<std::chrono::milliseconds::rep> electionTimeout;
    std::chrono::steady_clock::time_point electionDeadline;
    std::chrono::steady_clock::time_point heartbeatDeadline;
};
