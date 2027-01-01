#pragma once

#include "peer_client.hpp"
#include "raft_store.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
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
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;

    explicit RaftNode(int id, RaftStore& store, const ClusterConfig& config, PeerClient& peers,
                      Now now = Clock::now);

    Role currentRole() const { return role; }
    std::int64_t currentTerm() const { return state.currentTerm; }
    int nodeId() const { return id; }

    // Serialize calls with other node events. A storage error must stop the server.
    Clock::time_point nextDeadline() const { return deadline; }
    void handleTimeout();
    RequestVoteReply handleRequestVote(const RequestVoteRequest& request);
    void handleRequestVoteReply(int peerId, const RequestVoteReply& reply);
    AppendEntriesReply handleAppendEntries(const AppendEntriesRequest& request);
    void handleAppendEntriesReply(const AppendEntriesResult& result);

private:
    bool isPeer(int peerId) const;
    void scheduleAfter(std::chrono::milliseconds delay);
    void resetElectionTimer();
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
    const std::chrono::milliseconds heartbeatInterval;
    Now now;
    // Election as a follower or candidate, heartbeat as a leader.
    Clock::time_point deadline;
};
