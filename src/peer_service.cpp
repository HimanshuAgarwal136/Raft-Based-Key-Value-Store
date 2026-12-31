#include "peer_service.hpp"

#include "raft_event_loop.hpp"
#include "raft_node.hpp"

#include <cstdint>
#include <utility>

namespace {
// gRPC owns the default reactor, context and response until Finish.
// Exactly one of rejection, queued cancellation or dispatch finishes the RPC.
template<class Handler>
grpc::ServerUnaryReactor* acceptRequest(RaftEventLoop& loop, grpc::CallbackServerContext* context,
                                        int localId, int peerId, std::int64_t term, Handler handle) {
    auto* reactor = context->DefaultReactor();
    if (peerId < 1 || peerId > 3 || peerId == localId || term < 0) {
        reactor->Finish({grpc::StatusCode::INVALID_ARGUMENT, "Invalid peer or term"});
        return reactor;
    }

    auto dispatch = [context, reactor, handle](RaftNode& node) {
        if (context->IsCancelled()) {
            reactor->Finish(grpc::Status::CANCELLED);
            return;
        }
        try {
            handle(node);
        } catch (...) {
            reactor->Finish({grpc::StatusCode::UNAVAILABLE, "Raft storage failure"});
            throw;
        }
        reactor->Finish(grpc::Status::OK);
    };
    auto cancel = [reactor] {
        reactor->Finish({grpc::StatusCode::UNAVAILABLE, "Raft server stopping"});
    };
    const auto result = loop.postRequest(peerId, std::move(dispatch), cancel);
    if (result == RaftEventLoop::Admission::Full) {
        reactor->Finish({grpc::StatusCode::RESOURCE_EXHAUSTED, "Peer queue full"});
    } else if (result == RaftEventLoop::Admission::Stopped) {
        cancel();
    }
    return reactor;
}
} // namespace

PeerService::PeerService(int localId, RaftEventLoop& loop) : localId(localId), loop(loop) {}

grpc::ServerUnaryReactor* PeerService::RequestVote(grpc::CallbackServerContext* context,
                                                    const raft::rpc::RequestVoteRequest* request,
                                                    raft::rpc::RequestVoteReply* response) {
    const RequestVoteRequest vote{request->candidate_id(), request->term()};
    return acceptRequest(loop, context, localId, vote.candidateId, vote.term,
                         [vote, response](RaftNode& node) {
        const auto reply = node.handleRequestVote(vote);
        response->set_term(reply.term);
        response->set_vote_granted(reply.voteGranted);
    });
}

grpc::ServerUnaryReactor* PeerService::AppendEntries(grpc::CallbackServerContext* context,
                                                      const raft::rpc::AppendEntriesRequest* request,
                                                      raft::rpc::AppendEntriesReply* response) {
    const AppendEntriesRequest heartbeat{request->leader_id(), request->term()};
    return acceptRequest(loop, context, localId, heartbeat.leaderId, heartbeat.term,
                         [heartbeat, response](RaftNode& node) {
        const auto reply = node.handleAppendEntries(heartbeat);
        response->set_term(reply.term);
        response->set_success(reply.success);
    });
}
