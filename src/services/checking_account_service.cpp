#pragma once

#include <cstdint>
#include <optional>
#include <drogon/utils/coroutine.h>

#include <src/common/result.cpp>
#include <src/models/account_statement.cpp>
#include <src/models/balance.cpp>
#include <src/models/transaction.cpp>
#include <src/repositories/checking_account_repository.cpp>

enum TransactionErrors
{
    BALANCE_NOT_FOUND = 1,
    INSUFFICIENT_FUNDS = 2
};

class CheckingAccountService
{
public:
    explicit CheckingAccountService(const CheckingAccountRepository &checkingAccountRepository)
        : _checkingAccountRepository(checkingAccountRepository)
    {
    }

    drogon::Task<Result<Balance>> registerTransaction(std::int32_t customerId, Transaction transaction) const
    {
        const auto signedAmount = this->getTransactionAmountWithSign(transaction);
        const auto applyResult = co_await this->_checkingAccountRepository.applyTransaction(customerId, signedAmount, std::move(transaction));

        switch (applyResult.status)
        {
        case ApplyTransactionStatus::APPLIED:
            co_return Result<Balance>::success(applyResult.balance.value());
        case ApplyTransactionStatus::CUSTOMER_NOT_FOUND:
            co_return Result<Balance>::fail("BALANCE_NOT_FOUND", TransactionErrors::BALANCE_NOT_FOUND);
        case ApplyTransactionStatus::INSUFFICIENT_FUNDS:
        default:
            co_return Result<Balance>::fail("INSUFFICIENT_FUNDS", TransactionErrors::INSUFFICIENT_FUNDS);
        }
    }

    drogon::Task<std::optional<AccountStatement>> getAccountStatement(std::int32_t customerId) const
    {
        co_return co_await this->_checkingAccountRepository.getAccountStatement(customerId);
    }

private:
    CheckingAccountRepository _checkingAccountRepository;

    std::int32_t getTransactionAmountWithSign(const Transaction &transaction) const
    {
        return transaction.type == "d" ? -transaction.amount : transaction.amount;
    }
};
