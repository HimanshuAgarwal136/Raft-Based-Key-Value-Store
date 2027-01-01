#pragma once

#include <cstdint>

// Stage 1 only sends heartbeats. Every peer's log is empty.
struct AppendEntriesRequest {
    int leaderId;
    std::int64_t term;
};

struct AppendEntriesReply {
    std::int64_t term;
    bool success;
};

// Local call context. Only the reply travels back on the wire.
struct AppendEntriesResult {
    int peerId;
    std::int64_t requestTerm;
    AppendEntriesReply reply;
};
