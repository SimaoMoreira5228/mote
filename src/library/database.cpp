#include "library/database.hpp"
#include "migrations_generated.hpp"

#include <sqlite3.h>

#include <limits>
#include <mutex>
#include <string>
#include <utility>

namespace mote {

namespace {

struct __unsafe DatabaseLock {
    std::recursive_mutex mutex;
    bool transactionHeld = false;
};

__unsafe std::intptr_t createDatabaseLock() {
    return reinterpret_cast<std::intptr_t>(new DatabaseLock());
}

__unsafe void destroyDatabaseLock(std::intptr_t handle) {
    delete reinterpret_cast<DatabaseLock*>(handle);
}

__unsafe void lockDatabase(std::intptr_t handle) {
    if (handle != 0) {
        reinterpret_cast<DatabaseLock*>(handle)->mutex.lock();
    }
}

__unsafe void unlockDatabase(std::intptr_t handle) {
    if (handle != 0) {
        reinterpret_cast<DatabaseLock*>(handle)->mutex.unlock();
    }
}

__unsafe void holdTransactionLock(std::intptr_t handle) {
    if (handle != 0) {
        reinterpret_cast<DatabaseLock*>(handle)->transactionHeld = true;
    }
}

__unsafe void releaseTransactionLock(std::intptr_t handle) {
    if (handle == 0) {
        return;
    }
    auto* lock = reinterpret_cast<DatabaseLock*>(handle);
    if (lock->transactionHeld) {
        lock->transactionHeld = false;
        lock->mutex.unlock();
    }
}

class DatabaseGuard {
  public:
    explicit DatabaseGuard(std::intptr_t handle) : lockHandle(handle) {
        __unsafe { lockDatabase(lockHandle); }
    }
    ~DatabaseGuard() {
        __unsafe { unlockDatabase(lockHandle); }
    }
    DatabaseGuard(const DatabaseGuard&) = delete;
    DatabaseGuard& operator=(const DatabaseGuard&) = delete;

  private:
    std::intptr_t lockHandle = 0;
};

// SQLite is an external C library boundary not annotated for Safe C++.
__unsafe std::intptr_t sqliteOpenHandle(const std::string& path, std::string& error) {
    sqlite3* opened = nullptr;
    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX;
    const auto result = sqlite3_open_v2(path.c_str(), &opened, flags, nullptr);
    if (result != SQLITE_OK) {
        error = opened != nullptr ? sqlite3_errmsg(opened) : "sqlite open failed";
        if (opened != nullptr) {
            sqlite3_close(opened);
        }
        return 0;
    }
    sqlite3_busy_timeout(opened, 3000);
    sqlite3_extended_result_codes(opened, 1);
    return reinterpret_cast<std::intptr_t>(opened);
}

__unsafe void sqliteCloseHandle(std::intptr_t handle) {
    if (handle != 0) {
        sqlite3_close(reinterpret_cast<sqlite3*>(handle));
    }
}

__unsafe bool sqliteExecText(std::intptr_t handle, const std::string& sql, std::string& error) {
    char* message = nullptr;
    const auto result =
        sqlite3_exec(reinterpret_cast<sqlite3*>(handle), sql.c_str(), nullptr, nullptr, &message);
    if (result != SQLITE_OK) {
        error = message != nullptr ? message : sqlite3_errmsg(reinterpret_cast<sqlite3*>(handle));
        sqlite3_free(message);
        return false;
    }
    return true;
}

__unsafe int64_t sqliteLastInsertRowIdHandle(std::intptr_t handle) {
    return reinterpret_cast<sqlite3*>(handle) != nullptr
        ? sqlite3_last_insert_rowid(reinterpret_cast<sqlite3*>(handle))
        : 0;
}

__unsafe int sqliteChangesHandle(std::intptr_t handle) {
    return reinterpret_cast<sqlite3*>(handle) != nullptr
        ? sqlite3_changes(reinterpret_cast<sqlite3*>(handle))
        : 0;
}

__unsafe std::intptr_t
sqlitePrepareStatement(std::intptr_t dbHandle, const std::string& sql, std::string& error) {
    sqlite3_stmt* prepared = nullptr;
    const auto result = sqlite3_prepare_v2(
        reinterpret_cast<sqlite3*>(dbHandle),
        sql.empty() ? "" : sql.c_str(),
        static_cast<int>(sql.size()),
        &prepared,
        nullptr
    );
    if (result != SQLITE_OK) {
        error = sqlite3_errmsg(reinterpret_cast<sqlite3*>(dbHandle));
        return 0;
    }
    return reinterpret_cast<std::intptr_t>(prepared);
}

__unsafe void sqliteFinalizeStatement(std::intptr_t statement) {
    if (statement != 0) {
        sqlite3_finalize(reinterpret_cast<sqlite3_stmt*>(statement));
    }
}

__unsafe bool sqliteBindInt64Value(
    std::intptr_t dbHandle,
    std::intptr_t statement,
    int index,
    int64_t value,
    std::string& error
) {
    if (sqlite3_bind_int64(reinterpret_cast<sqlite3_stmt*>(statement), index, value) != SQLITE_OK) {
        error = sqlite3_errmsg(reinterpret_cast<sqlite3*>(dbHandle));
        return false;
    }
    return true;
}

__unsafe bool sqliteBindIntValue(
    std::intptr_t dbHandle,
    std::intptr_t statement,
    int index,
    int value,
    std::string& error
) {
    if (sqlite3_bind_int(reinterpret_cast<sqlite3_stmt*>(statement), index, value) != SQLITE_OK) {
        error = sqlite3_errmsg(reinterpret_cast<sqlite3*>(dbHandle));
        return false;
    }
    return true;
}

__unsafe bool sqliteBindTextView(
    std::intptr_t dbHandle,
    std::intptr_t statement,
    int index,
    std::string_view value,
    std::string& error
) {
    const auto result = sqlite3_bind_text(
        reinterpret_cast<sqlite3_stmt*>(statement),
        index,
        value.data(),
        static_cast<int>(value.size()),
        SQLITE_TRANSIENT
    );
    if (result != SQLITE_OK) {
        error = sqlite3_errmsg(reinterpret_cast<sqlite3*>(dbHandle));
        return false;
    }
    return true;
}

__unsafe bool sqliteBindDoubleValue(
    std::intptr_t dbHandle,
    std::intptr_t statement,
    int index,
    double value,
    std::string& error
) {
    if (sqlite3_bind_double(reinterpret_cast<sqlite3_stmt*>(statement), index, value) !=
        SQLITE_OK) {
        error = sqlite3_errmsg(reinterpret_cast<sqlite3*>(dbHandle));
        return false;
    }
    return true;
}

__unsafe bool sqliteBindNullValue(
    std::intptr_t dbHandle,
    std::intptr_t statement,
    int index,
    std::string& error
) {
    if (sqlite3_bind_null(reinterpret_cast<sqlite3_stmt*>(statement), index) != SQLITE_OK) {
        error = sqlite3_errmsg(reinterpret_cast<sqlite3*>(dbHandle));
        return false;
    }
    return true;
}

__unsafe bool sqliteBindBlobValue(
    std::intptr_t dbHandle,
    std::intptr_t statement,
    int index,
    std::span<const uint8_t> value,
    std::string& error
) {
    const auto result = sqlite3_bind_blob(
        reinterpret_cast<sqlite3_stmt*>(statement),
        index,
        value.data(),
        static_cast<int>(value.size()),
        SQLITE_TRANSIENT
    );
    if (result != SQLITE_OK) {
        error = sqlite3_errmsg(reinterpret_cast<sqlite3*>(dbHandle));
        return false;
    }
    return true;
}

__unsafe int
sqliteStepStatement(std::intptr_t dbHandle, std::intptr_t statement, std::string& error) {
    const auto result = sqlite3_step(reinterpret_cast<sqlite3_stmt*>(statement));
    if (result != SQLITE_ROW && result != SQLITE_DONE) {
        error = sqlite3_errmsg(reinterpret_cast<sqlite3*>(dbHandle));
        return -1;
    }
    return result;
}

__unsafe void sqliteResetStatement(std::intptr_t statement) {
    if (statement != 0) {
        auto* stmt = reinterpret_cast<sqlite3_stmt*>(statement);
        sqlite3_reset(stmt);
        sqlite3_clear_bindings(stmt);
    }
}

__unsafe bool sqliteColumnIsNull(std::intptr_t statement, int column) {
    auto* stmt = reinterpret_cast<sqlite3_stmt*>(statement);
    return stmt == nullptr || sqlite3_column_type(stmt, column) == SQLITE_NULL;
}

__unsafe int64_t sqliteColumnInt64Value(std::intptr_t statement, int column) {
    auto* stmt = reinterpret_cast<sqlite3_stmt*>(statement);
    return stmt != nullptr ? sqlite3_column_int64(stmt, column) : 0;
}

__unsafe std::string sqliteColumnTextValue(std::intptr_t statement, int column) {
    auto* stmt = reinterpret_cast<sqlite3_stmt*>(statement);
    if (stmt == nullptr) {
        return {};
    }
    const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt, column));
    const int size = sqlite3_column_bytes(stmt, column);
    if (text == nullptr || size <= 0) {
        return {};
    }
    return std::string(text, static_cast<size_t>(size));
}

__unsafe std::vector<uint8_t> sqliteColumnBlobValue(std::intptr_t statement, int column) {
    auto* stmt = reinterpret_cast<sqlite3_stmt*>(statement);
    if (stmt == nullptr) {
        return {};
    }
    const auto* bytes = static_cast<const uint8_t*>(sqlite3_column_blob(stmt, column));
    const int size = sqlite3_column_bytes(stmt, column);
    if (bytes == nullptr || size <= 0) {
        return {};
    }
    return std::vector<uint8_t>(bytes, bytes + size);
}

}

Database::Database() {
    __unsafe { lockHandle = createDatabaseLock(); }
}

Database::~Database() {
    close();
    __unsafe { destroyDatabaseLock(lockHandle); }
    lockHandle = 0;
}

Database::Database(Database&& other) noexcept :
    connection(other.connection), error(std::move(other.error)), lockHandle(other.lockHandle) {
    other.connection = 0;
    other.lockHandle = 0;
}

Outcome<void> Database::open(const std::string& path) {
    DatabaseGuard guard(lockHandle);
    close();
    connection = sqliteOpenHandle(path, error);
    if (connection == 0) {
        return failure("failed to open library database: " + error);
    }

    const std::string_view pragmas = "PRAGMA foreign_keys = ON;"
                                     "PRAGMA journal_mode = WAL;"
                                     "PRAGMA synchronous = NORMAL;"
                                     "PRAGMA temp_store = FILE;"
                                     "PRAGMA cache_size = -256;"
                                     "PRAGMA mmap_size = 0;"
                                     "PRAGMA wal_autocheckpoint = 256;";
    auto pragmaResult = exec(pragmas);
    if (!pragmaResult.has_value()) {
        close();
        return pragmaResult;
    }

    int version = 0;
    {
        Statement versionStatement(*this, "PRAGMA user_version;");
        if (!versionStatement.valid()) {
            error = versionStatement.error();
        } else if (versionStatement.step() == SQLITE_ROW) {
            version = static_cast<int>(versionStatement.columnInt(0));
        }
        if (!versionStatement.valid()) {
            close();
            return failure("failed to read schema version: " + error);
        }
    }

    if (version > migrations::kLatestSchemaVersion) {
        close();
        return failure("library database is newer than this version of Mote");
    }

    for (const auto& migration : migrations::kMigrations) {
        if (migration.version <= version) {
            continue;
        }
        if (migration.version != version + 1) {
            close();
            return failure("library database migration sequence has a gap");
        }
        auto beginResult = begin();
        if (!beginResult.has_value()) {
            close();
            return beginResult;
        }
        const std::string migrationSql = migration.sqlText();
        auto schemaResult = exec(migrationSql);
        if (!schemaResult.has_value()) {
            (void)rollback();
            close();
            return schemaResult;
        }
        auto setVersion = exec("PRAGMA user_version = " + std::to_string(migration.version) + ";");
        if (!setVersion.has_value()) {
            (void)rollback();
            close();
            return setVersion;
        }
        auto commitResult = commit();
        if (!commitResult.has_value()) {
            (void)rollback();
            close();
            return commitResult;
        }
        version = migration.version;
    }
    return {};
}

void Database::close() {
    DatabaseGuard guard(lockHandle);
    __unsafe { releaseTransactionLock(lockHandle); }
    if (connection != 0) {
        sqliteCloseHandle(connection);
        connection = 0;
    }
}

const std::string& Database::lastError() const {
    return error;
}

int64_t Database::lastInsertRowId() const {
    DatabaseGuard guard(lockHandle);
    return connection != 0 ? sqliteLastInsertRowIdHandle(connection) : 0;
}

int Database::changedRows() const {
    DatabaseGuard guard(lockHandle);
    return connection != 0 ? sqliteChangesHandle(connection) : 0;
}

Outcome<void> Database::exec(std::string_view sql) {
    DatabaseGuard guard(lockHandle);
    if (connection == 0) {
        return failure("database is not open");
    }
    const std::string text(sql);
    if (!sqliteExecText(connection, text, error)) {
        return failure(error);
    }
    return {};
}

Outcome<void> Database::begin() {
    DatabaseGuard guard(lockHandle);
    auto result = exec("BEGIN IMMEDIATE;");
    if (result.has_value()) {
        __unsafe { lockDatabase(lockHandle); }
        __unsafe { holdTransactionLock(lockHandle); }
    }
    return result;
}

Outcome<void> Database::commit() {
    DatabaseGuard guard(lockHandle);
    auto result = exec("COMMIT;");
    if (result.has_value()) {
        __unsafe { releaseTransactionLock(lockHandle); }
    }
    return result;
}

Outcome<void> Database::rollback() {
    DatabaseGuard guard(lockHandle);
    auto result = exec("ROLLBACK;");
    if (result.has_value()) {
        __unsafe { releaseTransactionLock(lockHandle); }
    }
    return result;
}

Statement::Statement(Database& db, std::string_view sql) : lockHandle(db.lockHandle) {
    __unsafe { lockDatabase(lockHandle); }
    if (db.connection == 0) {
        failure = "database is not open";
        failed = true;
        return;
    }
    if (sql.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        failure = "sql statement too large";
        failed = true;
        return;
    }
    database = db.connection;
    const std::string text(sql);
    statement = sqlitePrepareStatement(database, text, failure);
    if (statement == 0) {
        failed = true;
    }
}

Statement::~Statement() {
    sqliteFinalizeStatement(statement);
    __unsafe { unlockDatabase(lockHandle); }
}

bool Statement::valid() const {
    return !failed && statement != 0;
}

const std::string& Statement::error() const {
    return failure;
}

Statement& Statement::bind(int index, int64_t value) {
    if (valid()) {
        if (!sqliteBindInt64Value(database, statement, index, value, failure)) {
            failed = true;
        }
    }
    return *this;
}

Statement& Statement::bind(int index, int value) {
    if (valid()) {
        if (!sqliteBindIntValue(database, statement, index, value, failure)) {
            failed = true;
        }
    }
    return *this;
}

Statement& Statement::bind(int index, std::string_view value) {
    if (valid()) {
        if (value.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
            failure = "bind text too large";
            failed = true;
            return *this;
        }
        if (!sqliteBindTextView(database, statement, index, value, failure)) {
            failed = true;
        }
    }
    return *this;
}

Statement& Statement::bind(int index, double value) {
    if (valid()) {
        if (!sqliteBindDoubleValue(database, statement, index, value, failure)) {
            failed = true;
        }
    }
    return *this;
}

Statement& Statement::bindNull(int index) {
    if (valid()) {
        if (!sqliteBindNullValue(database, statement, index, failure)) {
            failed = true;
        }
    }
    return *this;
}

Statement& Statement::bindBlob(int index, std::span<const uint8_t> value) {
    if (valid()) {
        if (value.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
            failure = "bind blob too large";
            failed = true;
            return *this;
        }
        if (!sqliteBindBlobValue(database, statement, index, value, failure)) {
            failed = true;
        }
    }
    return *this;
}

int Statement::step() {
    if (!valid()) {
        return SQLITE_ERROR;
    }
    const auto result = sqliteStepStatement(database, statement, failure);
    if (result < 0) {
        failed = true;
        return SQLITE_ERROR;
    }
    return result;
}

void Statement::reset() {
    sqliteResetStatement(statement);
}

bool Statement::columnNull(int column) const {
    return sqliteColumnIsNull(statement, column);
}

int64_t Statement::columnInt(int column) const {
    return sqliteColumnInt64Value(statement, column);
}

std::string Statement::columnText(int column) const {
    return sqliteColumnTextValue(statement, column);
}

std::vector<uint8_t> Statement::columnBlob(int column) const {
    return sqliteColumnBlobValue(statement, column);
}

}
