#include <cstdlib>
#include <memory>
#include <string>
#include <vector>
#include <drogon/drogon.h>

#include <src/repositories/checking_account_repository.cpp>
#include <src/services/checking_account_service.cpp>
#include <src/controllers/customers_controller.cpp>

static std::string getEnvString(const char *name, const std::string &defaultValue)
{
	const char *value = std::getenv(name);
	return (value != nullptr && *value != '\0') ? std::string(value) : defaultValue;
}

static int getEnvInt(const char *name, int defaultValue)
{
	const char *value = std::getenv(name);
	return (value != nullptr && *value != '\0') ? std::stoi(value) : defaultValue;
}

int main()
{
	const auto databasePath = getEnvString("DATABASE_PATH", "/data/rinha.db");
	const auto port = getEnvInt("APP_PORT", 8000);
	// Handlers are non-blocking now, so a container limited to a fraction of a CPU
	// only needs one IO thread; extra threads just add context switching.
	const auto threads = getEnvInt("APP_THREADS", 1);
	// Each SQLite connection runs on its own thread, so keep the pool small.
	const auto dbConnections = getEnvInt("DATABASE_POOL_SIZE", 2);

	// Run on every connection. WAL mode is persistent in the file, so it is set once in
	// initializeSchema() instead (with retries: the switch can fail with "database is locked"
	// without going through busy_timeout while the other instance starts). synchronous=NORMAL in
	// WAL mode never corrupts the file; a crash can only lose the latest commits (like Postgres'
	// synchronous_commit=off).
	const std::vector<std::string> initializationQueries = {
		"PRAGMA busy_timeout=5000;",
		"PRAGMA synchronous=NORMAL;",
		"PRAGMA cache_size=-8000;",
	};
	const auto dbClientPtr = drogon::orm::DbClient::newSqlite3Client("filename=" + databasePath, dbConnections, initializationQueries);

	CheckingAccountRepository checkingAccountRepository(dbClientPtr);
	checkingAccountRepository.initializeSchema();
	CheckingAccountService checkingAccountService(checkingAccountRepository);

	drogon::app()
		.setLogLevel(trantor::Logger::kWarn)
		.addListener("0.0.0.0", port)
		.setThreadNum(threads)
		.enableServerHeader(false)
		.registerController(std::make_shared<CustomersController>(checkingAccountService))
		.run();
}
