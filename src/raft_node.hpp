#pragma once

#include "peer_client.hpp"
#include "raft_store.hpp"

#include <chrono>
#include <cstdint>
#include <random>
#include <unordered_set>
#include <vector>

struct ClusterConfig;

enum class Role {
    Follower,
    Candidate,
    Leader
};

class RaftNode {
public:
    static constexpr std::chrono::milliseconds tickInterval{100};

    explicit RaftNode(int id, RaftStore& store, const ClusterConfig& config, PeerClient& peers);

    Role currentRole() const { return role; }
    std::int64_t currentTerm() const { return state.currentTerm; }
    int nodeId() const { return id; }

    // Serialize calls with other node events. A storage error must stop the server.
    void tick();
    RequestVoteReply handleRequestVote(const RequestVoteRequest& request);
    void handleRequestVoteReply(int peerId, const RequestVoteReply& reply);
    AppendEntriesReply handleAppendEntries(const AppendEntriesRequest& request);
    void handleAppendEntriesReply(const AppendEntriesReply& reply);

private:
    void resetElectionTimer(int elapsedTicks);
    void startElection();
    void becomeLeader();
    void sendHeartbeats();
    void becomeFollower(std::int64_t term);

    RaftStore& store;
    PeerClient& peers;
    int id;
    std::vector<int> peerIds;
    Role role = Role::Follower;
    ElectionState state;
    std::unordered_set<int> votesReceived;
    std::mt19937 randomEngine{std::random_device{}()};
    std::uniform_int_distribution<std::int64_t> electionTimeoutDistribution;
    std::int64_t electionElapsedTicks = 0;
    std::int64_t electionTimeoutTicks = 0;
    std::int64_t heartbeatElapsedTicks = 0;
    const std::int64_t heartbeatIntervalTicks;
};
