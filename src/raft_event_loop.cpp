#include "raft_event_loop.hpp"

#include "raft_node.hpp"

#include <chrono>
#include <stdexcept>
#include <utility>

RaftEventLoop::RaftEventLoop(RaftNode& node) : node(node) {}

bool RaftEventLoop::handOffPeerEvent(PeerEvent event) {
    if (!event) {
        throw std::invalid_argument("A peer event needs a handler");
    }

    std::unique_lock lock(mutex);
    handoffChanged.wait(lock, [&] { return stopped || !offeredPeerEvent; });
    if (stopped) {
        return false;
    }

    offeredPeerEvent = &event;
    workAvailable.notify_one();
    handoffChanged.wait(lock, [&] { return stopped || offeredPeerEvent != &event; });
    if (offeredPeerEvent == &event) {
        offeredPeerEvent = nullptr;
        return false;
    }
    return true;
}

void RaftEventLoop::run() {
    using Clock = std::chrono::steady_clock;
    auto nextTick = Clock::now() + RaftNode::tickInterval;
    std::bernoulli_distribution chooseTick(0.5);
    while (true) {
        std::unique_lock lock(mutex);
        workAvailable.wait_until(lock, nextTick, [&] { return stopped || offeredPeerEvent; });
        if (stopped) {
            return;
        }

        const auto now = Clock::now();
        PeerEvent event;
        if (now >= nextTick && (!offeredPeerEvent || chooseTick(randomEngine))) {
            // Deliver one overdue tick and keep the original cadence after a stall.
            const auto missedIntervals = (now - nextTick) / RaftNode::tickInterval;
            nextTick += (missedIntervals + 1) * RaftNode::tickInterval;
        } else {
            event = std::move(*offeredPeerEvent);
            offeredPeerEvent = nullptr;
            handoffChanged.notify_all();
        }
        lock.unlock();

        try {
            if (event) {
                event(node);
            } else {
                node.tick();
            }
        } catch (...) {
            // A failed save must stop dispatch and release waiting workers.
            stop();
            throw;
        }
    }
}

void RaftEventLoop::stop() {
    {
        std::lock_guard lock(mutex);
        stopped = true;
    }
    workAvailable.notify_one();
    handoffChanged.notify_all();
}
