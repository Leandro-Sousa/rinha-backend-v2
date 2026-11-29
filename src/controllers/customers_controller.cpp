#pragma once

#include <chrono>
#include <format>
#include <drogon/HttpController.h>
#include <drogon/utils/coroutine.h>

#include <src/models/transaction.cpp>
#include <src/validators/transaction_body_validator.cpp>
#include <src/services/checking_account_service.cpp>

// Handlers are coroutines: while a request waits on Postgres the IO thread keeps serving
// other connections instead of blocking (the previous version blocked on every query).
class CustomersController : public drogon::HttpController<CustomersController, false>
{
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(CustomersController::newTransaction, "/clientes/{id}/transacoes", drogon::Post);
    ADD_METHOD_TO(CustomersController::getStatement, "/clientes/{id}/extrato", drogon::Get);
    METHOD_LIST_END

    explicit CustomersController(const CheckingAccountService &checkingAccountService) : _checkingAccountService(checkingAccountService)
    {
    }

    drogon::Task<drogon::HttpResponsePtr> newTransaction(drogon::HttpRequestPtr req, std::int32_t id) const
    {
        static const auto transactionBodyValidator = TransactionBodyValidator();
        const auto body = req->jsonObject();
        const auto validationResult = transactionBodyValidator.validate(body);
        if (validationResult.hasError())
        {
            co_return this->textResponse(drogon::HttpStatusCode::k422UnprocessableEntity, validationResult.getErrorMessage());
        }

        auto result = co_await this->_checkingAccountService.registerTransaction(id, this->jsonToTransaction(*body));
        if (result.isSuccess())
        {
            const auto &balance = result.getData();
            auto response = drogon::HttpResponse::newHttpResponse();
            response->setStatusCode(drogon::HttpStatusCode::k200OK);
            response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
            response->setBody(std::format("{{\"limite\":{},\"saldo\":{}}}", balance.limit, balance.amount));
            co_return response;
        }

        switch (result.getFailCode())
        {
        case TransactionErrors::BALANCE_NOT_FOUND:
            co_return this->textResponse(drogon::HttpStatusCode::k404NotFound, result.getFailMessage());
        case TransactionErrors::INSUFFICIENT_FUNDS:
            co_return this->textResponse(drogon::HttpStatusCode::k422UnprocessableEntity, result.getFailMessage());
        default:
            co_return this->textResponse(drogon::HttpStatusCode::k400BadRequest, "");
        }
    }

    drogon::Task<drogon::HttpResponsePtr> getStatement(drogon::HttpRequestPtr, std::int32_t id) const
    {
        const auto accountStatementOption = co_await this->_checkingAccountService.getAccountStatement(id);
        if (!accountStatementOption.has_value())
        {
            co_return this->textResponse(drogon::HttpStatusCode::k404NotFound, "");
        }

        auto response = drogon::HttpResponse::newHttpJsonResponse(this->accountStatementToJson(accountStatementOption.value()));
        response->setStatusCode(drogon::HttpStatusCode::k200OK);
        co_return response;
    }

private:
    CheckingAccountService _checkingAccountService;

    drogon::HttpResponsePtr textResponse(drogon::HttpStatusCode statusCode, const std::string &body) const
    {
        auto response = drogon::HttpResponse::newHttpResponse();
        response->setStatusCode(statusCode);
        if (!body.empty())
        {
            response->setBody(body);
        }
        return response;
    }

    Json::Value accountStatementToJson(const AccountStatement &accountStatement) const
    {
        const auto now = std::chrono::utc_clock::now();
        Json::Value accountStatementJson;
        auto &balanceJson = accountStatementJson["saldo"];
        balanceJson["total"] = accountStatement.balance.amount;
        balanceJson["data_extrato"] = std::format("{0:%F}T{0:%T}Z", now);
        balanceJson["limite"] = accountStatement.balance.limit;

        auto &transactionsJson = accountStatementJson["ultimas_transacoes"];
        transactionsJson = Json::Value(Json::arrayValue);
        for (const auto &transaction : accountStatement.latestTransactions)
        {
            const std::chrono::microseconds microseconds(transaction.createdAt);
            const std::chrono::time_point<std::chrono::utc_clock> dt(microseconds);
            Json::Value transactionJson;
            transactionJson["valor"] = transaction.amount;
            transactionJson["tipo"] = transaction.type;
            transactionJson["descricao"] = transaction.description;
            transactionJson["realizada_em"] = std::format("{0:%F}T{0:%T}Z", dt);
            transactionsJson.append(std::move(transactionJson));
        }

        return accountStatementJson;
    }

    Transaction jsonToTransaction(const Json::Value &jsonBody) const
    {
        const auto now = std::chrono::utc_clock::now();
        const auto nowInMicroSeconds = std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch());
        return Transaction(
            static_cast<std::int32_t>(jsonBody["valor"].asInt()),
            jsonBody["descricao"].asString(),
            jsonBody["tipo"].asString(),
            nowInMicroSeconds.count());
    }
};
