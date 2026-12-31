#pragma once

#include <array>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <random>

class RaftNode;

class RaftEventLoop {
public:
    using Handler = std::function<void(RaftNode&)>;
    enum class Admission { Accepted, Full, Stopped };
    enum class Input { Request, VoteReply, HeartbeatReply };

    explicit RaftEventLoop(std::size_t requestLimit);

    Admission postRequest(int peerId, Handler handle, std::function<void()> cancel);

    // Reserve before issuing an RPC. Every completion, including a timeout,
    // must return its slot through postReply.
    bool reserveReply(int peerId, Input input);
    void postReply(int peerId, Input input, Handler handle);

    void run(RaftNode& node);
    void stop();

private:
    struct Event {
        int peerId;
        Input input;
        Handler handle;
        std::function<void()> cancel;
    };

    struct Pending {
        std::size_t requests = 0;
        std::size_t votes = 0;
        std::size_t heartbeats = 0;
    };

    std::size_t& pendingCount(int peerId, Input input);
    void dispatch(RaftNode& node);

    const std::size_t requestLimit;
    std::mt19937 randomEngine{std::random_device{}()};
    std::mutex mutex;
    std::condition_variable workAvailable;
    std::deque<Event> events;
    std::array<Pending, 3> pending{};
    bool stopped = false;
};
