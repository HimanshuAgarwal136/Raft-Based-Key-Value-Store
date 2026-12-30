#include "raft_node.hpp"

RaftNode::RaftNode(int id, RaftStore& store)
    : store(store), id(id), state(store.loadElectionState()) {}
