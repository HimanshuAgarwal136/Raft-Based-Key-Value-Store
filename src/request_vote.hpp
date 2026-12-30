#pragma once

#include <cstdint>

struct RequestVoteRequest {
    int candidateId;
    std::int64_t term;
};

struct RequestVoteReply {
    std::int64_t term;
    bool voteGranted;
};
