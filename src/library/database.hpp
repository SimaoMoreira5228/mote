#pragma once

#include "core/outcome.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct sqlite3;

namespace mote {

class Database {
  public:
    Database();
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    Database(Database&& other) noexcept;
    Database& operator=(Database&& other) = delete;

    Outcome<void> open(const std::string& path);
    void close();

    const std::string& lastError() const MOTE_LIFETIMEBOUND;
    int64_t lastInsertRowId() const;
    int changedRows() const;

    Outcome<void> exec(std::string_view sql);
    Outcome<void> begin();
    Outcome<void> commit();
    Outcome<void> rollback();

  private:
    friend class Statement;

    std::intptr_t connection = 0;
    std::string error;
    std::intptr_t lockHandle = 0;
};

class Statement {
  public:
    Statement(Database& database, std::string_view sql);
    ~Statement();

    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    Statement(Statement&&) = delete;
    Statement& operator=(Statement&&) = delete;

    bool valid() const;
    const std::string& error() const MOTE_LIFETIMEBOUND;

    Statement& bind(int index, int64_t value) MOTE_LIFETIMEBOUND;
    Statement& bind(int index, int value) MOTE_LIFETIMEBOUND;
    Statement& bind(int index, std::string_view value) MOTE_LIFETIMEBOUND;
    Statement& bind(int index, double value) MOTE_LIFETIMEBOUND;
    Statement& bindNull(int index) MOTE_LIFETIMEBOUND;
    Statement& bindBlob(int index, std::span<const uint8_t> value) MOTE_LIFETIMEBOUND;

    int step();
    void reset();

    bool columnNull(int column) const;
    int64_t columnInt(int column) const;
    std::string columnText(int column) const;
    std::vector<uint8_t> columnBlob(int column) const;

  private:
    std::intptr_t lockHandle = 0;
    std::intptr_t database = 0;
    std::intptr_t statement = 0;
    std::string failure;
    bool failed = false;
};

}
