#include "grpc_peer_client.hpp"

#include "cluster_config.hpp"
#include "raft_node.hpp"

#include <grpcpp/grpcpp.h>
#include <utility>

GrpcPeerClient::GrpcPeerClient(int localId, const ClusterConfig& config, RaftEventLoop& loop,
                               std::chrono::milliseconds timeout, int messageLimit)
    : loop(loop), timeout(timeout) {
    grpc::ChannelArguments options;
    options.SetMaxSendMessageSize(messageLimit);
    options.SetMaxReceiveMessageSize(messageLimit);
    for (const auto& peer : config.nodes) {
        if (peer.id != localId) {
            auto channel = grpc::CreateCustomChannel(peer.address, grpc::InsecureChannelCredentials(),
                                                     options);
            stubs.emplace(peer.id, raft::rpc::RaftPeer::NewStub(channel));
        }
    }
}

GrpcPeerClient::~GrpcPeerClient() {
    // The Raft loop has returned, so it cannot initiate another send.
    std::unique_lock lock(mutex);
    for (auto* context : active) {
        context->TryCancel();
    }
    drained.wait(lock, [&] { return active.empty(); });
}

template<class Request, class Reply, class Start, class Deliver>
void GrpcPeerClient::send(int peerId, RaftEventLoop::Input input, Request request,
                          Start start, Deliver deliver) {
    auto& stub = *stubs.at(peerId);
    if (!loop.reserveReply(peerId, input)) {
        return;
    }

    struct Call {
        grpc::ClientContext context;
        Request request;
        Reply reply;
    };
    auto call = std::make_shared<Call>();
    call->request = std::move(request);
    call->context.set_deadline(std::chrono::system_clock::now() + timeout);
    {
        std::lock_guard lock(mutex);
        active.insert(&call->context);
    }
    auto done = [this, peerId, input, call, deliver](grpc::Status status) {
        // A failed transport has no Raft reply, but still consumes its reservation.
        loop.postReply(peerId, input, [ok = status.ok(), reply = call->reply, deliver](RaftNode& node) {
            if (ok) {
                deliver(node, reply);
            }
        });
        std::lock_guard lock(mutex);
        active.erase(&call->context);
        if (active.empty()) {
            drained.notify_one();
        }
    };
    start(stub, *call, std::move(done));
}

void GrpcPeerClient::sendRequestVote(int peerId, RequestVoteRequest request) {
    raft::rpc::RequestVoteRequest vote;
    vote.set_candidate_id(request.candidateId);
    vote.set_term(request.term);
    send<raft::rpc::RequestVoteRequest, raft::rpc::RequestVoteReply>(
        peerId, RaftEventLoop::Input::VoteReply, std::move(vote),
        [](Stub& stub, auto& call, auto done) {
            stub.async()->RequestVote(&call.context, &call.request, &call.reply, std::move(done));
        },
        [peerId, term = request.term](RaftNode& node, const auto& reply) {
            const bool granted = reply.term() == term && reply.vote_granted();
            node.handleRequestVoteReply(peerId, {reply.term(), granted});
        });
}

void GrpcPeerClient::sendAppendEntries(int peerId, AppendEntriesRequest request) {
    raft::rpc::AppendEntriesRequest heartbeat;
    heartbeat.set_leader_id(request.leaderId);
    heartbeat.set_term(request.term);
    send<raft::rpc::AppendEntriesRequest, raft::rpc::AppendEntriesReply>(
        peerId, RaftEventLoop::Input::HeartbeatReply, std::move(heartbeat),
        [](Stub& stub, auto& call, auto done) {
            stub.async()->AppendEntries(&call.context, &call.request, &call.reply, std::move(done));
        },
        [peerId, term = request.term](RaftNode& node, const auto& reply) {
            node.handleAppendEntriesReply({peerId, term, {reply.term(), reply.success()}});
        });
}
