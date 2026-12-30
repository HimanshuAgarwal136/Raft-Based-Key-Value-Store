#include "raft_node.hpp"

#include "cluster_config.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace {
std::int64_t ticksFor(std::chrono::milliseconds duration) {
    // Round positive durations up to a whole number of ticks.
    return 1 + (duration.count() - 1) / RaftNode::tickInterval.count();
}
} // namespace

RaftNode::RaftNode(int id, RaftStore& store, const ClusterConfig& config, PeerClient& peers)
    : store(store), peers(peers), id(id), state(store.loadElectionState()),
      electionTimeoutMs(config.electionTimeoutMin.count(), config.electionTimeoutMax.count()),
      heartbeatIntervalTicks(ticksFor(config.heartbeatInterval)) {
    for (const auto& node : config.nodes) {
        if (node.id != id) {
            peerIds.push_back(node.id);
        }
    }
    resetElectionTimer(0);
}

void RaftNode::resetElectionTimer(int elapsedTicks) {
    electionElapsedTicks = elapsedTicks;
    const auto timeout = std::chrono::milliseconds{electionTimeoutMs(randomEngine)};
    electionTimeoutTicks = ticksFor(timeout);
}

void RaftNode::tick() {
    if (role == Role::Leader) {
        ++heartbeatElapsedTicks;
        if (heartbeatElapsedTicks >= heartbeatIntervalTicks) {
            sendHeartbeats();
        }
        return;
    }

    ++electionElapsedTicks;
    if (electionElapsedTicks >= electionTimeoutTicks) {
        startElection();
    }
}

void RaftNode::startElection() {
    if (state.currentTerm == std::numeric_limits<std::int64_t>::max()) {
        throw std::overflow_error("Cannot increment the Raft term");
    }

    const ElectionState nextState{state.currentTerm + 1, id};
    store.saveElectionState(nextState);
    state = nextState;
    role = Role::Candidate;
    votesReceived = {id};
    resetElectionTimer(0);

    const RequestVoteRequest request{id, state.currentTerm};
    for (int peerId : peerIds) {
        peers.sendRequestVote(peerId, request);
    }
}

RequestVoteReply RaftNode::handleRequestVote(const RequestVoteRequest& request) {
    if (request.term < state.currentTerm) {
        return {state.currentTerm, false};
    }

    const bool newerTerm = request.term > state.currentTerm;
    if (!newerTerm && state.votedFor && state.votedFor != request.candidateId) {
        return {state.currentTerm, false};
    }

    // All logs are empty in Stage 1, so every candidate passes the log check.
    if (newerTerm || !state.votedFor) {
        const ElectionState nextState{request.term, request.candidateId};
        store.saveElectionState(nextState);
        state = nextState;
    }

    if (newerTerm) {
        role = Role::Follower;
        votesReceived.clear();
    }

    // The grant can fall between ticks. The next tick completes a partial interval.
    resetElectionTimer(-1);
    return {state.currentTerm, true};
}

void RaftNode::handleRequestVoteReply(int peerId, const RequestVoteReply& reply) {
    // Even a reply that arrives after we won can reveal a newer term.
    if (reply.term > state.currentTerm) {
        const bool wasLeader = role == Role::Leader;
        becomeFollower(reply.term);
        if (wasLeader) {
            // A leader has no running election timer to resume.
            resetElectionTimer(-1);
        }
        return;
    }

    if (role != Role::Candidate || reply.term != state.currentTerm || !reply.voteGranted) {
        return;
    }

    if (std::ranges::find(peerIds, peerId) == peerIds.end()) {
        return;
    }

    votesReceived.insert(peerId);
    const auto clusterSize = peerIds.size() + 1;
    if (votesReceived.size() > clusterSize / 2) {
        becomeLeader();
    }
}

void RaftNode::becomeLeader() {
    role = Role::Leader;
    electionElapsedTicks = 0;
    sendHeartbeats();
}

void RaftNode::sendHeartbeats() {
    const AppendEntriesRequest heartbeat{id, state.currentTerm};
    for (int peerId : peerIds) {
        peers.sendAppendEntries(peerId, heartbeat);
    }
    heartbeatElapsedTicks = 0;
}

void RaftNode::becomeFollower(std::int64_t term) {
    // Stepping down in the same term must preserve the vote already cast.
    if (term > state.currentTerm) {
        const ElectionState nextState{term, std::nullopt};
        store.saveElectionState(nextState);
        state = nextState;
    }
    role = Role::Follower;
    votesReceived.clear();
}

AppendEntriesReply RaftNode::handleAppendEntries(const AppendEntriesRequest& request) {
    if (request.term < state.currentTerm) {
        return {state.currentTerm, false};
    }

    // Stage 1 heartbeats always match the empty log.
    becomeFollower(request.term);
    resetElectionTimer(-1);
    return {state.currentTerm, true};
}

void RaftNode::handleAppendEntriesReply(const AppendEntriesReply& reply) {
    // Stage 1 has no log replication progress to track.
    if (reply.term <= state.currentTerm) {
        return;
    }

    const bool wasLeader = role == Role::Leader;
    becomeFollower(reply.term);
    if (wasLeader) {
        resetElectionTimer(-1);
    }
}
