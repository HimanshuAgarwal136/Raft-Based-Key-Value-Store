#include "raft_store.hpp"

#include <stdexcept>
#include <string>

namespace {
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

void check(sqlite3* db, int result, const char* operation) {
    if (result != SQLITE_OK) {
        throw std::runtime_error(std::string(operation) + ": " + sqlite3_errmsg(db));
    }
}

Statement prepare(sqlite3* db, const char* sql) {
    sqlite3_stmt* statement = nullptr;
    check(db, sqlite3_prepare_v2(db, sql, -1, &statement, nullptr), "Prepare election query");
    return Statement{statement, sqlite3_finalize};
}
} // namespace

RaftStore::RaftStore(const std::filesystem::path& databasePath) {
    sqlite3* connection = nullptr;
    const int result = sqlite3_open(databasePath.c_str(), &connection);
    db.reset(connection);
    check(db.get(), result, "Open Raft database");

    constexpr auto setup = R"sql(
        PRAGMA synchronous = EXTRA;
        BEGIN;
        CREATE TABLE IF NOT EXISTS election_state (
            id INTEGER PRIMARY KEY CHECK (id = 1),
            current_term INTEGER NOT NULL CHECK (current_term >= 0),
            voted_for INTEGER CHECK (voted_for IN (1, 2, 3))
        ) STRICT;
        INSERT INTO election_state (id, current_term, voted_for)
        VALUES (1, 0, NULL) ON CONFLICT(id) DO NOTHING;
        COMMIT;
    )sql";
    check(db.get(), sqlite3_exec(db.get(), setup, nullptr, nullptr, nullptr),
          "Initialize Raft database");
}

ElectionState RaftStore::loadElectionState() const {
    auto query = prepare(db.get(), "SELECT current_term, voted_for FROM election_state WHERE id = 1");
    const int result = sqlite3_step(query.get());
    if (result == SQLITE_DONE) {
        throw std::runtime_error("Missing election state");
    }
    if (result != SQLITE_ROW) {
        throw std::runtime_error(std::string("Read election state: ") + sqlite3_errmsg(db.get()));
    }

    ElectionState state;
    state.currentTerm = sqlite3_column_int64(query.get(), 0);
    if (sqlite3_column_type(query.get(), 1) != SQLITE_NULL) {
        state.votedFor = sqlite3_column_int(query.get(), 1);
    }
    return state;
}

void RaftStore::saveElectionState(const ElectionState& state) {
    try {
        saveElectionStateOnce(state);
    } catch (const std::runtime_error&) {
        saveElectionStateOnce(state);
    }
}

void RaftStore::saveElectionStateOnce(const ElectionState& state) {
    // One UPDATE commits the term and vote together. Only a new term frees a cast vote.
    auto update = prepare(db.get(), R"sql(
        UPDATE election_state SET current_term = ?1, voted_for = ?2
        WHERE id = 1 AND (
            current_term < ?1 OR
            (current_term = ?1 AND (voted_for IS NULL OR voted_for = ?2))
        )
    )sql");
    check(db.get(), sqlite3_bind_int64(update.get(), 1, state.currentTerm), "Bind term");
    const int voteResult = state.votedFor ? sqlite3_bind_int(update.get(), 2, *state.votedFor)
                                          : sqlite3_bind_null(update.get(), 2);
    check(db.get(), voteResult, "Bind vote");
    if (sqlite3_step(update.get()) != SQLITE_DONE) {
        throw std::runtime_error(std::string("Save election state: ") + sqlite3_errmsg(db.get()));
    }
    if (sqlite3_changes(db.get()) != 1) {
        throw std::runtime_error("Cannot decrease the term or change a vote in the same term");
    }
}
