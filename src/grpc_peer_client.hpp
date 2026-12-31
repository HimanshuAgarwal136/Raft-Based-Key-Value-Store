#pragma once

#include "peer_client.hpp"
#include "raft.grpc.pb.h"
#include "raft_event_loop.hpp"

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

struct ClusterConfig;

class GrpcPeerClient final : public PeerClient {
public:
    GrpcPeerClient(int localId, const ClusterConfig& config, RaftEventLoop& loop,
                   std::chrono::milliseconds timeout, int messageLimit);
    ~GrpcPeerClient() override;

    void sendRequestVote(int peerId, RequestVoteRequest request) override;
    void sendAppendEntries(int peerId, AppendEntriesRequest request) override;

private:
    using Stub = raft::rpc::RaftPeer::Stub;

    template<class Request, class Reply, class Start, class Deliver>
    void send(int peerId, RaftEventLoop::Input input, Request request, Start start, Deliver deliver);

    RaftEventLoop& loop;
    std::chrono::milliseconds timeout;
    std::unordered_map<int, std::unique_ptr<Stub>> stubs;
    std::mutex mutex;
    std::condition_variable drained;
    std::unordered_set<grpc::ClientContext*> active;
};
