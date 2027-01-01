#include "cluster_config.hpp"
#include "raft_node.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace std::chrono_literals;

const ClusterConfig config{
    .heartbeatInterval = 45ms,
    .electionTimeoutMin = 120ms,
    .electionTimeoutMax = 250ms,
    .nodes = {{1, "A"}, {2, "B"}, {3, "C"}},
};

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
    RaftNode::Clock::time_point now{};
    RaftNode node{2, store, config, peers, [this] { return now; }};

    void advanceTo(RaftNode::Clock::time_point time) {
        require(time >= now, "Clock moved backwards");
        now = time;
        node.handleTimeout();
    }

    void expire() { advanceTo(node.nextDeadline()); }

    void checkElectionWindow() const {
        const auto delay = node.nextDeadline() - now;
        require(delay >= config.electionTimeoutMin && delay <= config.electionTimeoutMax,
                "Election deadline outside configured bounds");
    }

    void winFirstElection() {
        expire();
        node.handleRequestVoteReply(1, {.term = 1, .voteGranted = true});
        require(peers.heartbeatTargets.size() == 2, "Expected two initial heartbeats");
    }
};

void electionStartsAtTimeout() {
    NodeB b;
    b.checkElectionWindow();
    b.advanceTo(b.node.nextDeadline() - 1ms);
    require(b.peers.voteTargets.empty(), "Election started early");
    b.expire();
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

void voteGrantStartsFreshTimeout() {
    NodeB b;
    b.advanceTo(b.node.nextDeadline() - 1ms);
    require(b.node.handleRequestVote({1, 1}).voteGranted, "Expected a grant before timeout");
    b.checkElectionWindow();
    b.advanceTo(b.now + 1ms);
    require(b.peers.voteTargets.empty(), "Vote grant left the old deadline active");
    b.expire();
    require(b.peers.voteTargets.size() == 2, "B should campaign after the full timeout");
}

void rejectedVoteDoesNotPostponeElection() {
    NodeB b;
    b.expire();
    b.advanceTo(b.node.nextDeadline() - 1ms);
    const auto deadline = b.node.nextDeadline();
    require(!b.node.handleRequestVote({3, 1}).voteGranted, "Candidate changed its self-vote");
    b.advanceTo(deadline);
    require(b.store.loadElectionState().currentTerm == 2, "Denial postponed the next campaign");
}

void delayedVoteCannotWinAnotherTerm() {
    NodeB b;
    b.expire();
    b.expire();
    require(b.peers.voteTargets.size() == 4, "B should request votes in both terms");
    b.node.handleRequestVoteReply(1, {1, true});
    b.node.handleRequestVoteReply(3, {2, false});
    require(b.peers.heartbeatTargets.empty(), "A stale grant or a denial elected B");
    b.node.handleRequestVoteReply(3, {2, true});
    require(b.peers.lastHeartbeat.term == 2, "B should win term 2 with one peer grant");
}

void onlyConfiguredPeersCanElectTheCandidate() {
    NodeB b;
    b.expire();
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
        require(b.node.nextDeadline() == b.now + config.heartbeatInterval,
                "Heartbeat interval differs from configuration");
        b.advanceTo(b.node.nextDeadline() - 1ms);
        require(b.peers.heartbeatTargets.empty(), "Periodic heartbeat sent early");
        b.expire();
        require(std::ranges::is_permutation(b.peers.heartbeatTargets, std::vector{1, 3}),
                "Expected one heartbeat per peer on each deadline");
    }
    require(b.peers.voteTargets.size() == 2, "Leader started another election");
}

void sameTermHeartbeatEndsCampaignAndPreservesVote() {
    NodeB b;
    b.expire();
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
    b.checkElectionWindow();
    const auto deadline = b.node.nextDeadline();
    b.advanceTo(deadline - 1ms);
    const auto reply = b.node.handleAppendEntries({3, 3});
    require(!reply.success && reply.term == 4, "Stale heartbeat should report term 4");
    b.advanceTo(deadline);
    require(b.peers.lastVoteRequest.term == 5, "Stale heartbeat delayed the election");
}

void sameTermReplyKeepsHeartbeatSchedule() {
    NodeB b;
    b.winFirstElection();
    const auto deadline = b.node.nextDeadline();
    b.advanceTo(deadline - 1ms);
    b.node.handleAppendEntriesReply({3, 1, {1, true}});
    b.advanceTo(deadline);
    require(b.peers.heartbeatTargets.size() == 4, "Acknowledgment moved the heartbeat deadline");
}

void higherTermVoteReplyStopsLeader() {
    NodeB b;
    b.winFirstElection();
    b.node.handleRequestVoteReply(3, {.term = 2, .voteGranted = false});
    const auto state = b.store.loadElectionState();
    require(state.currentTerm == 2 && !state.votedFor, "Vote rejection did not advance the term");
    b.checkElectionWindow();
    b.advanceTo(b.now + config.heartbeatInterval);
    require(b.peers.heartbeatTargets.size() == 2, "B kept leading after a newer vote reply");
}

void higherTermHeartbeatReplyStopsLeader() {
    NodeB b;
    b.winFirstElection();
    b.node.handleAppendEntriesReply({3, 1, {.term = 2, .success = false}});
    const auto state = b.store.loadElectionState();
    require(state.currentTerm == 2 && !state.votedFor, "Heartbeat rejection did not advance the term");

    b.node.handleAppendEntriesReply({1, 1, {.term = 1, .success = true}});
    b.checkElectionWindow();
    b.advanceTo(b.now + config.heartbeatInterval);
    require(b.peers.heartbeatTargets.size() == 2, "B kept leading after a newer heartbeat reply");
    b.advanceTo(b.node.nextDeadline() - 1ms);
    require(b.store.loadElectionState().currentTerm == 2, "Former leader timed out early");
    b.expire();
    require(b.peers.lastVoteRequest.term == 3, "Former leader never restarted its election timer");
}

void overdueDeadlineFiresOnce() {
    NodeB b;
    b.advanceTo(b.now + 5s);
    b.checkElectionWindow();
    b.node.handleTimeout();
    require(b.node.currentTerm() == 1 && b.peers.voteTargets.size() == 2,
            "Delayed dispatch replayed elections");
    b.node.handleRequestVoteReply(1, {1, true});
    b.advanceTo(b.now + 5s);
    b.node.handleTimeout();
    require(b.peers.heartbeatTargets.size() == 4, "Delayed dispatch replayed heartbeats");
    require(b.node.nextDeadline() == b.now + config.heartbeatInterval,
            "Next heartbeat was not scheduled from the late send");
}

void heartbeatDisplacesOverdueElection() {
    NodeB b;
    b.now = b.node.nextDeadline() + 1s;
    require(b.node.handleAppendEntries({3, 2}).success, "Expected a valid heartbeat");
    b.checkElectionWindow();
    b.node.handleTimeout();
    require(b.peers.voteTargets.empty(), "Superseded deadline started a campaign");
}
void onlyPeerRepliesCanAdvanceTerm() {
    NodeB b;
    b.winFirstElection();
    b.node.handleAppendEntriesReply({2, 1, {7, false}});
    b.node.handleRequestVoteReply(4, {7, false});
    require(b.node.currentRole() == Role::Leader && b.node.currentTerm() == 1,
            "Self or unknown peer changed the term");
    b.node.handleAppendEntriesReply({3, 1, {2, false}});
    b.expire();
    b.node.handleRequestVoteReply(1, {3, true});
    require(b.node.currentRole() == Role::Leader && b.node.currentTerm() == 3,
            "Expected a new campaign to succeed");
    b.node.handleAppendEntriesReply({1, 1, {4, false}});
    require(b.node.currentRole() == Role::Follower && b.node.currentTerm() == 4,
            "An old request hid a newer reply term");
}
} // namespace

int main() {
    try {
        electionStartsAtTimeout();
        voteIsBoundToOneCandidatePerTerm();
        voteGrantStartsFreshTimeout();
        rejectedVoteDoesNotPostponeElection();
        delayedVoteCannotWinAnotherTerm();
        onlyConfiguredPeersCanElectTheCandidate();
        leaderSendsOncePerRound();
        sameTermHeartbeatEndsCampaignAndPreservesVote();
        staleHeartbeatDoesNotPostponeElection();
        sameTermReplyKeepsHeartbeatSchedule();
        higherTermVoteReplyStopsLeader();
        higherTermHeartbeatReplyStopsLeader();
        overdueDeadlineFiresOnce();
        heartbeatDisplacesOverdueElection();
        onlyPeerRepliesCanAdvanceTerm();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
