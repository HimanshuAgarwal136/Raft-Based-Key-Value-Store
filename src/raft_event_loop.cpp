#include "raft_event_loop.hpp"

#include "raft_node.hpp"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
const char* roleName(Role role) {
    switch (role) {
    case Role::Follower: return "follower";
    case Role::Candidate: return "candidate";
    case Role::Leader: return "leader";
    }
    throw std::logic_error("Unknown Raft role");
}
} // namespace

RaftEventLoop::RaftEventLoop(std::size_t requestLimit) : requestLimit(requestLimit) {}

std::size_t& RaftEventLoop::pendingCount(int peerId, Input input) {
    auto& peer = pending.at(peerId - 1);
    switch (input) {
    case Input::Request: return peer.requests;
    case Input::VoteReply: return peer.votes;
    case Input::HeartbeatReply: return peer.heartbeats;
    }
    throw std::logic_error("Unknown Raft event");
}

RaftEventLoop::Admission RaftEventLoop::postRequest(
    int peerId, Handler handle, std::function<void()> cancel) {
    std::lock_guard lock(mutex);
    if (stopped) {
        return Admission::Stopped;
    }
    auto& count = pendingCount(peerId, Input::Request);
    if (count >= requestLimit) {
        return Admission::Full;
    }
    events.push_back({peerId, Input::Request, std::move(handle), std::move(cancel)});
    ++count;
    workAvailable.notify_one();
    return Admission::Accepted;
}

bool RaftEventLoop::reserveReply(int peerId, Input input) {
    std::lock_guard lock(mutex);
    // A slow heartbeat must not use the last slot for a new election.
    auto& count = pendingCount(peerId, input);
    if (stopped || count >= requestLimit) {
        return false;
    }
    ++count;
    return true;
}

void RaftEventLoop::postReply(int peerId, Input input, Handler handle) {
    std::lock_guard lock(mutex);
    if (!stopped) {
        events.push_back({peerId, input, std::move(handle), {}});
        workAvailable.notify_one();
    }
}

void RaftEventLoop::run(RaftNode& node) {
    try {
        dispatch(node);
    } catch (...) {
        stop();
        throw;
    }
}

void RaftEventLoop::dispatch(RaftNode& node) {
    using Clock = std::chrono::steady_clock;
    auto nextTick = Clock::now() + RaftNode::tickInterval;
    std::bernoulli_distribution chooseTick(0.5);
    auto lastRole = node.currentRole();
    std::int64_t lastTerm = -1;
    while (true) {
        if (lastRole != node.currentRole() || lastTerm != node.currentTerm()) {
            lastRole = node.currentRole();
            lastTerm = node.currentTerm();
            std::cout << "node=" << node.nodeId() << " term=" << lastTerm
                      << " role=" << roleName(lastRole) << std::endl;
        }
        std::unique_lock lock(mutex);
        workAvailable.wait_until(lock, nextTick, [&] { return stopped || !events.empty(); });
        if (stopped) {
            return;
        }

        const auto now = Clock::now();
        if (now >= nextTick && (events.empty() || chooseTick(randomEngine))) {
            // Deliver one overdue tick and keep the original cadence after a stall.
            const auto missedIntervals = (now - nextTick) / RaftNode::tickInterval;
            nextTick += (missedIntervals + 1) * RaftNode::tickInterval;
            lock.unlock();
            node.tick();
            continue;
        }

        auto event = std::move(events.front());
        events.pop_front();
        --pendingCount(event.peerId, event.input);
        lock.unlock();
        event.handle(node);
    }
}

void RaftEventLoop::stop() {
    std::deque<Event> abandoned;
    {
        std::lock_guard lock(mutex);
        stopped = true;
        abandoned.swap(events);
    }
    workAvailable.notify_one();
    for (auto& event : abandoned) {
        if (event.cancel) {
            event.cancel();
        }
    }
}
