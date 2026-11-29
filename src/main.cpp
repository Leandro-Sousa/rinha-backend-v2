#include <cstdlib>
#include <memory>
#include <string>
#include <drogon/drogon.h>

#include <src/repositories/checking_account_repository.cpp>
#include <src/services/checking_account_service.cpp>
#include <src/controllers/customers_controller.cpp>

static int getEnvInt(const char *name, int defaultValue)
{
	const char *value = std::getenv(name);
	return (value != nullptr && *value != '\0') ? std::stoi(value) : defaultValue;
}

int main()
{
	const auto connectionString = std::string(std::getenv("DATABASE_CONNECTION_STRING"));
	const auto port = getEnvInt("APP_PORT", 8000);
	// Handlers are non-blocking now, so a container limited to a fraction of a CPU
	// only needs one IO thread; extra threads just add context switching.
	const auto threads = getEnvInt("APP_THREADS", 1);
	const auto dbConnections = getEnvInt("DATABASE_POOL_SIZE", 8);

	const auto dbClientPtr = drogon::orm::DbClient::newPgClient(connectionString, dbConnections);

	CheckingAccountRepository checkingAccountRepository(dbClientPtr);
	CheckingAccountService checkingAccountService(checkingAccountRepository);

	drogon::app()
		.setLogLevel(trantor::Logger::kWarn)
		.addListener("0.0.0.0", port)
		.setThreadNum(threads)
		.enableServerHeader(false)
		.registerController(std::make_shared<CustomersController>(checkingAccountService))
		.run();
}
