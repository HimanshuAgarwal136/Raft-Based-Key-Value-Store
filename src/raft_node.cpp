#include "raft_node.hpp"

#include "cluster_config.hpp"

RaftNode::RaftNode(int id, RaftStore& store, const ClusterConfig& config, PeerClient& peers)
    : store(store), peers(peers), id(id), state(store.loadElectionState()),
      electionTimeout(config.electionTimeoutMin.count(), config.electionTimeoutMax.count()) {
    resetElectionDeadline();
}

void RaftNode::resetElectionDeadline() {
    const auto timeout = std::chrono::milliseconds{electionTimeout(randomEngine)};
    electionDeadline = std::chrono::steady_clock::now() + timeout;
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

    resetElectionDeadline();
    return {state.currentTerm, true};
}
