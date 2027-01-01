#include "raft_node.hpp"

#include "cluster_config.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

RaftNode::RaftNode(int id, RaftStore& store, const ClusterConfig& config, PeerClient& peers,
                   Now now)
    : store(store), peers(peers), id(id), state(store.loadElectionState()),
      electionTimeoutDistribution(config.electionTimeoutMin.count(),
                                  config.electionTimeoutMax.count()),
      heartbeatInterval(config.heartbeatInterval), now(std::move(now)) {
    for (const auto& node : config.nodes) {
        if (node.id != id) {
            peerIds.push_back(node.id);
        }
    }
    resetElectionTimer();
}

void RaftNode::scheduleAfter(std::chrono::milliseconds delay) {
    const auto start = now();
    const auto remaining = Clock::time_point::max() - start;
    if (delay > std::chrono::duration_cast<std::chrono::milliseconds>(remaining)) {
        throw std::overflow_error("Raft deadline exceeds the monotonic clock range");
    }
    deadline = start + delay;
}

void RaftNode::resetElectionTimer() {
    scheduleAfter(std::chrono::milliseconds{electionTimeoutDistribution(randomEngine)});
}

void RaftNode::handleTimeout() {
    if (now() < deadline) {
        return;
    }
    if (role == Role::Leader) {
        sendHeartbeats();
    } else {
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
    resetElectionTimer();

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

    resetElectionTimer();
    return {state.currentTerm, true};
}

bool RaftNode::isPeer(int peerId) const {
    return std::ranges::find(peerIds, peerId) != peerIds.end();
}

void RaftNode::handleRequestVoteReply(int peerId, const RequestVoteReply& reply) {
    if (!isPeer(peerId)) {
        return;
    }

    // Even a reply that arrives after we won can reveal a newer term.
    if (reply.term > state.currentTerm) {
        const bool wasLeader = role == Role::Leader;
        becomeFollower(reply.term);
        if (wasLeader) {
            // A leader has no running election timer to resume.
            resetElectionTimer();
        }
        return;
    }

    if (role != Role::Candidate || reply.term != state.currentTerm || !reply.voteGranted) {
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
    sendHeartbeats();
}

void RaftNode::sendHeartbeats() {
    const AppendEntriesRequest heartbeat{id, state.currentTerm};
    for (int peerId : peerIds) {
        peers.sendAppendEntries(peerId, heartbeat);
    }
    scheduleAfter(heartbeatInterval);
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
    resetElectionTimer();
    return {state.currentTerm, true};
}

void RaftNode::handleAppendEntriesReply(const AppendEntriesResult& result) {
    // An old call can still discover a higher term. Its sending term will matter
    // for replication progress, never for deciding whether to step down.
    if (!isPeer(result.peerId) || result.reply.term <= state.currentTerm) {
        return;
    }

    const bool wasLeader = role == Role::Leader;
    becomeFollower(result.reply.term);
    if (wasLeader) {
        resetElectionTimer();
    }
}
