#pragma once

#include "request_vote.hpp"

class PeerClient {
public:
    virtual ~PeerClient() = default;

    // Start one send and return without waiting for the peer's reply.
    // Deliver results later through the node's serialized event handling.
    virtual void sendRequestVote(int peerId, RequestVoteRequest request) = 0;
};
