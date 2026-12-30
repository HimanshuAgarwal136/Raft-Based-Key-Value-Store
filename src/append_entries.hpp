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
