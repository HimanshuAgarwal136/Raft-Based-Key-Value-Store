#pragma once

#include "raft.grpc.pb.h"

class RaftEventLoop;

class PeerService final : public raft::rpc::RaftPeer::CallbackService {
public:
    PeerService(int localId, RaftEventLoop& loop);

    grpc::ServerUnaryReactor* RequestVote(grpc::CallbackServerContext* context,
                                         const raft::rpc::RequestVoteRequest* request,
                                         raft::rpc::RequestVoteReply* response) override;

    grpc::ServerUnaryReactor* AppendEntries(grpc::CallbackServerContext* context,
                                           const raft::rpc::AppendEntriesRequest* request,
                                           raft::rpc::AppendEntriesReply* response) override;

private:
    int localId;
    RaftEventLoop& loop;
};
