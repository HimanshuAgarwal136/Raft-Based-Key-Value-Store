#include "raft_node.hpp"

#include "cluster_config.hpp"

#include <limits>
#include <stdexcept>

RaftNode::RaftNode(int id, RaftStore& store, const ClusterConfig& config, PeerClient& peers)
    : store(store), peers(peers), id(id), state(store.loadElectionState()),
      electionTimeoutMs(config.electionTimeoutMin.count(), config.electionTimeoutMax.count()) {
    for (const auto& node : config.nodes) {
        if (node.id != id) {
            peerIds.push_back(node.id);
        }
    }
    resetElectionTimer(0);
}

void RaftNode::resetElectionTimer(int elapsedTicks) {
    electionElapsedTicks = elapsedTicks;
    const auto timeoutMs = electionTimeoutMs(randomEngine);
    // Round positive durations up to a whole number of ticks.
    electionTimeoutTicks = 1 + (timeoutMs - 1) / tickInterval.count();
}

void RaftNode::tick() {
    if (role == Role::Leader) {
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
