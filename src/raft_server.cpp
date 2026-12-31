#include "cluster_config.hpp"
#include "grpc_peer_client.hpp"
#include "peer_service.hpp"
#include "raft_event_loop.hpp"
#include "raft_node.hpp"
#include "raft_store.hpp"

#include <grpcpp/grpcpp.h>
#include <pthread.h>
#include <signal.h>

#include <chrono>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

namespace {
using namespace std::chrono_literals;

constexpr auto rpcTimeout = 500ms;
constexpr int maxMessageBytes = 64 * 1024;
constexpr std::size_t pendingPerPeerAndKind = 8;

sigset_t blockShutdownSignals() {
    // Block before starting gRPC so all workers inherit the mask.
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    const int error = pthread_sigmask(SIG_BLOCK, &signals, nullptr);
    if (error != 0) {
        throw std::system_error(error, std::generic_category(), "Block shutdown signals");
    }
    return signals;
}

void serve(const NodeConfig& local, const ClusterConfig& config, const char* database) {
    const auto signals = blockShutdownSignals();
    RaftStore store(database);
    RaftEventLoop loop(pendingPerPeerAndKind);
    GrpcPeerClient client(local.id, config, loop, rpcTimeout, maxMessageBytes);
    RaftNode node(local.id, store, config, client);
    PeerService service(local.id, loop);

    grpc::ServerBuilder builder;
    builder.SetMaxReceiveMessageSize(maxMessageBytes);
    builder.SetMaxSendMessageSize(maxMessageBytes);
    builder.AddListeningPort(local.address, grpc::InsecureServerCredentials());
    builder.RegisterService(&service);
    auto server = builder.BuildAndStart();
    if (!server) {
        throw std::runtime_error("Cannot listen on " + local.address);
    }
    std::cout << "node=" << local.id << " listening=" << local.address << std::endl;

    std::exception_ptr failure;
    const auto mainThread = pthread_self();
    std::jthread raft([&] {
        try {
            loop.run(node);
        } catch (...) {
            failure = std::current_exception();
            // Wake sigwait so a permanent storage failure terminates this process.
            pthread_kill(mainThread, SIGTERM);
        }
    });

    int signal;
    const int error = sigwait(&signals, &signal);
    loop.stop();
    raft.join();
    server->Shutdown(std::chrono::system_clock::now() + rpcTimeout);
    server->Wait();
    if (failure) {
        std::rethrow_exception(failure);
    }
    if (error != 0) {
        throw std::system_error(error, std::generic_category(), "Wait for shutdown");
    }
    std::cout << "node=" << local.id << " stopped" << std::endl;
}
} // namespace

int main(int argc, char* argv[]) {
    if (argc != 7 || std::string_view(argv[1]) != "--id" ||
        std::string_view(argv[3]) != "--config" || std::string_view(argv[5]) != "--database") {
        std::cerr << "Usage: raft_server --id <node-id> --config <path> --database <path>\n";
        return EXIT_FAILURE;
    }
    try {
        const auto config = loadClusterConfig(argv[4]);
        for (const auto& local : config.nodes) {
            if (std::to_string(local.id) == argv[2]) {
                serve(local, config, argv[6]);
                return EXIT_SUCCESS;
            }
        }
        std::cerr << "Unknown node ID: " << argv[2] << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    }
    return EXIT_FAILURE;
}
