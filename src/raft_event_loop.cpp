#include "raft_event_loop.hpp"

#include "raft_node.hpp"

#include <stdexcept>
#include <utility>

RaftEventLoop::RaftEventLoop(RaftNode& node, std::size_t tickCapacity)
    : node(node), tickCapacity(tickCapacity) {
    if (tickCapacity == 0) {
        throw std::invalid_argument("The tick buffer must hold at least one tick");
    }
}

bool RaftEventLoop::tryPostTick() {
    {
        std::lock_guard lock(mutex);
        if (stopped || pendingTicks == tickCapacity) {
            return false;
        }
        ++pendingTicks;
    }
    workAvailable.notify_one();
    return true;
}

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
    std::bernoulli_distribution chooseTick(0.5);
    while (true) {
        std::unique_lock lock(mutex);
        workAvailable.wait(lock, [&] { return stopped || pendingTicks > 0 || offeredPeerEvent; });
        if (stopped) {
            return;
        }

        PeerEvent event;
        if (pendingTicks > 0 && (!offeredPeerEvent || chooseTick(randomEngine))) {
            --pendingTicks;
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
