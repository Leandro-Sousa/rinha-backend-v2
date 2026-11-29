#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <drogon/orm/DbClient.h>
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

// All reads/writes are a single SQL statement each, so every request costs exactly one
// round trip and Postgres' row lock on `balances` serializes concurrent writes atomically.
class CheckingAccountRepository
{
public:
    explicit CheckingAccountRepository(drogon::orm::DbClientPtr dbClientPtr) : _dbClientPtr(std::move(dbClientPtr))
    {
    }

    drogon::Task<ApplyTransactionResult> applyTransaction(std::int32_t customerId, std::int32_t signedAmount, Transaction transaction) const
    {
        // Updates the balance only if the limit allows it, inserts the transaction only if the
        // update happened, and always returns exactly one row so 404 and 422 can be told apart.
        static const std::string command =
            "WITH updated AS ("
            "  UPDATE balances SET amount = amount + $2::integer"
            "  WHERE customer_id = $1::integer AND amount + $2::integer + \"limit\" >= 0"
            "  RETURNING \"limit\", amount"
            "), inserted AS ("
            "  INSERT INTO transactions(customer_id, \"type\", amount, description, created_at)"
            "  SELECT $1::integer, $3::text, $4::integer, $5::text, $6::bigint FROM updated"
            ")"
            " SELECT u.\"limit\", u.amount,"
            "        EXISTS(SELECT 1 FROM balances WHERE customer_id = $1::integer)::integer AS customer_exists"
            " FROM (SELECT 1) AS d LEFT JOIN updated AS u ON true;";

        const auto result = co_await this->_dbClientPtr->execSqlCoro(
            command, customerId, signedAmount, transaction.type, transaction.amount, transaction.description, transaction.createdAt);

        const auto row = result[0];
        if (!row["limit"].isNull())
        {
            co_return ApplyTransactionResult{
                ApplyTransactionStatus::APPLIED,
                Balance(row["limit"].as<std::int32_t>(), row["amount"].as<std::int32_t>())};
        }

        const auto customerExists = row["customer_exists"].as<std::int32_t>() == 1;
        co_return ApplyTransactionResult{
            customerExists ? ApplyTransactionStatus::INSUFFICIENT_FUNDS : ApplyTransactionStatus::CUSTOMER_NOT_FOUND,
            std::nullopt};
    }

    drogon::Task<std::optional<AccountStatement>> getAccountStatement(std::int32_t customerId) const
    {
        // Balance + last 10 transactions from one consistent snapshot.
        static const std::string command =
            "SELECT b.\"limit\", b.amount AS balance, t.\"type\", t.amount, t.description, t.created_at"
            " FROM balances AS b"
            " LEFT JOIN LATERAL ("
            "   SELECT id, \"type\", amount, description, created_at FROM transactions"
            "   WHERE customer_id = b.customer_id ORDER BY id DESC LIMIT 10"
            " ) AS t ON true"
            " WHERE b.customer_id = $1::integer"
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
};
