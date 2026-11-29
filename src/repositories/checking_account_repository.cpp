#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <drogon/orm/DbClient.h>
#include <drogon/orm/Exception.h>
#include <trantor/utils/Logger.h>
#include <drogon/utils/coroutine.h>

#include <src/models/account_statement.cpp>
#include <src/models/balance.cpp>
#include <src/models/transaction.cpp>

enum class ApplyTransactionStatus
{
    APPLIED,
    CUSTOMER_NOT_FOUND,
    INSUFFICIENT_FUNDS
};

struct ApplyTransactionResult
{
    ApplyTransactionStatus status;
    std::optional<Balance> balance;
};

// SQLite file shared by both API instances. SQLite allows a single writer across processes,
// so every write is ONE statement: the write lock is held only for that statement and never
// across coroutine hops (a CPU-throttled process holding the lock would stall the other one).
class CheckingAccountRepository
{
public:
    explicit CheckingAccountRepository(drogon::orm::DbClientPtr dbClientPtr) : _dbClientPtr(std::move(dbClientPtr))
    {
    }

    // Idempotent: both instances run it concurrently at startup (busy_timeout serializes them).
    // Drogon prepares one statement per call, so each DDL statement is executed separately.
    void initializeSchema() const
    {
        static const std::array<std::string, 6> statements = {
            // Persistent in the database file: switching once is enough for every connection.
            "PRAGMA journal_mode=WAL;",

            "CREATE TABLE IF NOT EXISTS balances ("
            "  customer_id INTEGER PRIMARY KEY,"
            "  \"limit\" INTEGER NOT NULL,"
            "  amount INTEGER NOT NULL,"
            "  pending_type TEXT,"
            "  pending_amount INTEGER,"
            "  pending_description TEXT,"
            "  pending_created_at INTEGER"
            ");",

            "CREATE TABLE IF NOT EXISTS transactions ("
            "  id INTEGER PRIMARY KEY,"
            "  customer_id INTEGER NOT NULL,"
            "  \"type\" TEXT NOT NULL,"
            "  amount INTEGER NOT NULL,"
            "  description TEXT NOT NULL,"
            "  created_at INTEGER NOT NULL"
            ");",

            "CREATE INDEX IF NOT EXISTS ix_transactions_customer_id_id ON transactions(customer_id, id DESC);",

            // The balance UPDATE carries the transaction data in the pending_* columns; this trigger
            // records it inside the same statement, so update + insert are atomic.
            "CREATE TRIGGER IF NOT EXISTS trg_register_transaction AFTER UPDATE OF amount ON balances "
            "BEGIN "
            "  INSERT INTO transactions(customer_id, \"type\", amount, description, created_at) "
            "  VALUES (NEW.customer_id, NEW.pending_type, NEW.pending_amount, NEW.pending_description, NEW.pending_created_at); "
            "END;",

            "INSERT OR IGNORE INTO balances(customer_id, \"limit\", amount) VALUES "
            "(1, 100000, 0), (2, 80000, 0), (3, 1000000, 0), (4, 10000000, 0), (5, 500000, 0);",
        };

        for (const auto &statement : statements)
        {
            this->execWithRetry(statement);
        }
    }

    drogon::Task<ApplyTransactionResult> applyTransaction(std::int32_t customerId, std::int32_t signedAmount, Transaction transaction) const
    {
        static const std::string command =
            "UPDATE balances SET amount = amount + ?2,"
            "  pending_type = ?3, pending_amount = ?4, pending_description = ?5, pending_created_at = ?6"
            " WHERE customer_id = ?1 AND amount + ?2 + \"limit\" >= 0"
            " RETURNING \"limit\", amount;";

        const auto result = co_await this->_dbClientPtr->execSqlCoro(
            command, customerId, signedAmount, transaction.type, transaction.amount, transaction.description, transaction.createdAt);

        if (!result.empty())
        {
            const auto row = result[0];
            co_return ApplyTransactionResult{
                ApplyTransactionStatus::APPLIED,
                Balance(row["limit"].as<std::int32_t>(), row["amount"].as<std::int32_t>())};
        }

        // Failure path only: tell 404 from 422 with a read-only lookup.
        static const std::string existsCommand = "SELECT 1 FROM balances WHERE customer_id = ?1;";
        const auto existsResult = co_await this->_dbClientPtr->execSqlCoro(existsCommand, customerId);
        co_return ApplyTransactionResult{
            existsResult.empty() ? ApplyTransactionStatus::CUSTOMER_NOT_FOUND : ApplyTransactionStatus::INSUFFICIENT_FUNDS,
            std::nullopt};
    }

    drogon::Task<std::optional<AccountStatement>> getAccountStatement(std::int32_t customerId) const
    {
        // Balance + last 10 transactions from one consistent snapshot.
        static const std::string command =
            "SELECT b.\"limit\", b.amount AS balance, t.\"type\", t.amount, t.description, t.created_at"
            " FROM balances AS b"
            " LEFT JOIN ("
            "   SELECT id, \"type\", amount, description, created_at FROM transactions"
            "   WHERE customer_id = ?1 ORDER BY id DESC LIMIT 10"
            " ) AS t ON 1 = 1"
            " WHERE b.customer_id = ?1"
            " ORDER BY t.id DESC;";

        const auto result = co_await this->_dbClientPtr->execSqlCoro(command, customerId);
        if (result.empty())
        {
            co_return std::nullopt;
        }

        const auto firstRow = result[0];
        const auto balance = Balance(firstRow["limit"].as<std::int32_t>(), firstRow["balance"].as<std::int32_t>());

        TransactionList transactions;
        transactions.reserve(result.size());
        for (const auto &row : result)
        {
            if (row["type"].isNull())
            {
                continue;
            }
            transactions.emplace_back(
                row["amount"].as<std::int32_t>(),
                row["description"].as<std::string>(),
                row["type"].as<std::string>(),
                row["created_at"].as<std::int64_t>());
        }

        co_return AccountStatement(balance, std::move(transactions));
    }

private:
    drogon::orm::DbClientPtr _dbClientPtr;

    // Startup only: the other instance may hold the lock while it creates the same schema.
    void execWithRetry(const std::string &statement) const
    {
        constexpr int maxAttempts = 100;
        for (int attempt = 1;; ++attempt)
        {
            try
            {
                this->_dbClientPtr->execSqlSync(statement);
                return;
            }
            catch (const drogon::orm::DrogonDbException &exception)
            {
                if (attempt >= maxAttempts)
                {
                    throw;
                }
                LOG_WARN << "Schema statement failed (attempt " << attempt << "), retrying: " << exception.base().what();
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }
    }
};
