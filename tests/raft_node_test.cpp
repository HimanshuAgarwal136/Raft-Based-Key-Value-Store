#include "cluster_config.hpp"
#include "raft_node.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace std::chrono_literals;

// Both bounds round up to 10 ticks, keeping the election deadline deterministic.
const ClusterConfig config{
    .heartbeatInterval = 100ms,
    .electionTimeoutMin = 901ms,
    .electionTimeoutMax = 1000ms,
    .nodes = {{1, "A"}, {2, "B"}, {3, "C"}},
};
constexpr int electionTicks = 10;
constexpr int heartbeatTicks = 1;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

class RecordingPeerClient : public PeerClient {
public:
    void sendRequestVote(int peerId, RequestVoteRequest request) override {
        voteTargets.push_back(peerId);
        lastVoteRequest = request;
    }

    void sendAppendEntries(int peerId, AppendEntriesRequest request) override {
        heartbeatTargets.push_back(peerId);
        lastHeartbeat = request;
    }

    std::vector<int> voteTargets;
    std::vector<int> heartbeatTargets;
    RequestVoteRequest lastVoteRequest{};
    AppendEntriesRequest lastHeartbeat{};
};

struct NodeB {
    RaftStore store{":memory:"};
    RecordingPeerClient peers;
    RaftNode node{2, store, config, peers};

    void advance(int ticks) {
        for (int i = 0; i < ticks; ++i) {
            node.tick();
        }
    }

    void winFirstElection() {
        advance(electionTicks);
        node.handleRequestVoteReply(1, {.term = 1, .voteGranted = true});
        require(peers.heartbeatTargets.size() == 2, "Expected two initial heartbeats");
    }
};

void electionStartsAtTimeout() {
    NodeB b;
    b.advance(electionTicks - 1);
    require(b.peers.voteTargets.empty(), "Election started early");
    b.node.tick();
    require(std::ranges::is_permutation(b.peers.voteTargets, std::vector{1, 3}),
            "B should ask A and C once each");
    require(b.peers.lastVoteRequest.candidateId == 2 && b.peers.lastVoteRequest.term == 1,
            "Wrong candidate or term in vote request");
    const auto state = b.store.loadElectionState();
    require(state.currentTerm == 1 && state.votedFor == 2, "Missing term 1 self-vote");
    require(b.peers.heartbeatTargets.empty(), "A self-vote alone elected B");
}

void voteIsBoundToOneCandidatePerTerm() {
    NodeB b;
    require(b.node.handleRequestVote({1, 5}).voteGranted, "First vote rejected");
    require(b.node.handleRequestVote({1, 5}).voteGranted, "Repeated vote rejected");
    require(!b.node.handleRequestVote({3, 5}).voteGranted, "B voted twice in term 5");
    const auto stale = b.node.handleRequestVote({3, 4});
    require(!stale.voteGranted && stale.term == 5, "Stale candidate should learn term 5");
    require(b.store.loadElectionState().votedFor == 1, "Rejection changed the saved vote");
    require(b.node.handleRequestVote({3, 6}).voteGranted, "New term should allow a new vote");
    const auto state = b.store.loadElectionState();
    require(state.currentTerm == 6 && state.votedFor == 3, "Wrong term or vote after grant");
}

void voteGrantSkipsPartialTick() {
    NodeB b;
    b.advance(electionTicks - 1);
    require(b.node.handleRequestVote({1, 1}).voteGranted, "Expected a grant before timeout");
    b.advance(electionTicks);
    require(b.peers.voteTargets.empty(), "Vote grant counted a partial tick as a full tick");
    b.node.tick();
    require(b.peers.voteTargets.size() == 2, "B should campaign after the full timeout");
}

void rejectedVoteDoesNotPostponeElection() {
    NodeB b;
    b.advance(electionTicks);
    b.advance(electionTicks - 1);
    require(!b.node.handleRequestVote({3, 1}).voteGranted, "Candidate changed its self-vote");
    b.node.tick();
    require(b.store.loadElectionState().currentTerm == 2, "Denial postponed the next campaign");
}

void delayedVoteCannotWinAnotherTerm() {
    NodeB b;
    b.advance(2 * electionTicks);
    require(b.peers.voteTargets.size() == 4, "B should request votes in both terms");
    b.node.handleRequestVoteReply(1, {1, true});
    b.node.handleRequestVoteReply(3, {2, false});
    require(b.peers.heartbeatTargets.empty(), "A stale grant or a denial elected B");
    b.node.handleRequestVoteReply(3, {2, true});
    require(b.peers.lastHeartbeat.term == 2, "B should win term 2 with one peer grant");
}

void onlyConfiguredPeersCanElectTheCandidate() {
    NodeB b;
    b.advance(electionTicks);
    b.node.handleRequestVoteReply(2, {1, true});
    b.node.handleRequestVoteReply(4, {1, true});
    require(b.peers.heartbeatTargets.empty(), "Self or unknown peer supplied a majority");
}

void leaderSendsOncePerRound() {
    NodeB b;
    b.winFirstElection();
    require(std::ranges::is_permutation(b.peers.heartbeatTargets, std::vector{1, 3}),
            "Expected one initial heartbeat per peer");
    require(b.peers.lastHeartbeat.leaderId == 2 && b.peers.lastHeartbeat.term == 1,
            "Wrong leader or term in the heartbeat");
    b.node.handleRequestVoteReply(1, {1, true});
    b.node.handleRequestVoteReply(3, {1, true});
    require(b.peers.heartbeatTargets.size() == 2, "Late grants triggered another initial send");
    for (int round = 1; round <= 3; ++round) {
        b.peers.heartbeatTargets.clear();
        b.advance(heartbeatTicks - 1);
        require(b.peers.heartbeatTargets.empty(), "Periodic heartbeat sent early");
        b.node.tick();
        require(std::ranges::is_permutation(b.peers.heartbeatTargets, std::vector{1, 3}),
                "Expected one heartbeat per peer on each tick");
    }
    require(b.peers.voteTargets.size() == 2, "Leader started another election");
}

void sameTermHeartbeatEndsCampaignAndPreservesVote() {
    NodeB b;
    b.advance(electionTicks);
    const auto reply = b.node.handleAppendEntries({3, 1});
    require(reply.success && reply.term == 1, "Same-term heartbeat rejected");
    b.node.handleRequestVoteReply(1, {1, true});
    require(b.peers.heartbeatTargets.empty(), "Former candidate counted a delayed vote");
    require(b.store.loadElectionState().votedFor == 2, "Stepping down erased the self-vote");
    require(!b.node.handleRequestVote({1, 1}).voteGranted, "B voted twice after stepping down");
}

void staleHeartbeatDoesNotPostponeElection() {
    NodeB b;
    require(b.node.handleAppendEntries({1, 4}).success, "Expected B to accept term 4");
    b.advance(electionTicks);
    require(b.peers.voteTargets.empty(), "Accepted heartbeat failed to skip the partial tick");
    const auto reply = b.node.handleAppendEntries({3, 3});
    require(!reply.success && reply.term == 4, "Stale heartbeat should report term 4");
    b.node.tick();
    require(b.peers.lastVoteRequest.term == 5, "Stale heartbeat delayed the election");
}

void sameTermReplyKeepsHeartbeatSchedule() {
    NodeB b;
    b.winFirstElection();
    b.advance(heartbeatTicks - 1);
    b.node.handleAppendEntriesReply({1, true});
    b.node.tick();
    require(b.peers.heartbeatTargets.size() == 4, "Acknowledgment moved the heartbeat deadline");
}

void higherTermVoteReplyStopsLeader() {
    NodeB b;
    b.winFirstElection();
    b.node.handleRequestVoteReply(3, {.term = 2, .voteGranted = false});
    const auto state = b.store.loadElectionState();
    require(state.currentTerm == 2 && !state.votedFor, "Vote rejection did not advance the term");
    b.advance(heartbeatTicks);
    require(b.peers.heartbeatTargets.size() == 2, "B kept leading after a newer vote reply");
}

void higherTermHeartbeatReplyStopsLeader() {
    NodeB b;
    b.winFirstElection();
    b.node.handleAppendEntriesReply({.term = 2, .success = false});
    const auto state = b.store.loadElectionState();
    require(state.currentTerm == 2 && !state.votedFor, "Heartbeat rejection did not advance the term");

    b.node.handleAppendEntriesReply({.term = 1, .success = true});
    b.advance(heartbeatTicks);
    require(b.peers.heartbeatTargets.size() == 2, "B kept leading after a newer heartbeat reply");
    b.advance(electionTicks - heartbeatTicks);
    require(b.store.loadElectionState().currentTerm == 2, "Former leader timed out early");
    b.node.tick();
    require(b.peers.lastVoteRequest.term == 3, "Former leader never restarted its election timer");
}
} // namespace

int main() {
    try {
        electionStartsAtTimeout();
        voteIsBoundToOneCandidatePerTerm();
        voteGrantSkipsPartialTick();
        rejectedVoteDoesNotPostponeElection();
        delayedVoteCannotWinAnotherTerm();
        onlyConfiguredPeersCanElectTheCandidate();
        leaderSendsOncePerRound();
        sameTermHeartbeatEndsCampaignAndPreservesVote();
        staleHeartbeatDoesNotPostponeElection();
        sameTermReplyKeepsHeartbeatSchedule();
        higherTermVoteReplyStopsLeader();
        higherTermHeartbeatReplyStopsLeader();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
