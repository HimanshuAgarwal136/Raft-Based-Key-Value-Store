#pragma once

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <random>

class RaftNode;

class RaftEventLoop {
public:
    using PeerEvent = std::function<void(RaftNode&)>;

    RaftEventLoop(RaftNode& node, std::size_t tickCapacity);

    // The timer decides what to do if the tick buffer is full.
    bool tryPostTick();

    // A network worker waits until the loop takes the event or stops.
    // Acceptance does not mean the RPC has completed.
    bool handOffPeerEvent(PeerEvent event);

    // Run on one thread. Stop and join all workers before destroying the loop.
    void run();
    void stop();

private:
    RaftNode& node;
    const std::size_t tickCapacity;
    std::mt19937 randomEngine{std::random_device{}()};

    std::mutex mutex;
    std::condition_variable workAvailable;
    std::condition_variable handoffChanged;
    std::size_t pendingTicks = 0;
    // The offering worker owns the event until the consumer moves it out.
    PeerEvent* offeredPeerEvent = nullptr;
    bool stopped = false;
};
