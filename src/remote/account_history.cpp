#include "remote/account_service.hpp"

#include "core/clock.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace mote {

bool RemoteAccountService::historyEligible(int64_t listenedMs, int64_t durationMs) {
    if (listenedMs <= 0 || durationMs <= 0) {
        return false;
    }
    const int64_t threshold = std::min<int64_t>(30000, std::max<int64_t>(5000, durationMs / 2));
    return listenedMs >= threshold && listenedMs <= durationMs + 2000;
}

Outcome<int64_t> RemoteAccountService::recordListening(
    RemoteAccountDeps deps,
    const std::string& remoteId,
    int64_t startedAtMs,
    int64_t durationMs,
    int64_t listenedMs,
    bool privateSession
) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (remoteId.empty() || startedAtMs < 0) {
        return failure("invalid listening report");
    }

    bool historySetting = false;
    auto setting = deps.library().getSetting("remote_history_enabled");
    if (setting.has_value() && setting->has_value()) {
        historySetting = **setting == "1";
    }
    const bool participant = !privateSession && historySetting && capabilityFlags.historyReporting;
    const bool eligible = participant && historyEligible(listenedMs, durationMs);
    const std::string state = eligible ? "pending" : "skipped";

    auto& db = deps.library().database();
    Statement upsert(
        db,
        "INSERT INTO remote_history_reports("
        "account_id, remote_id, started_at, listened_ms, eligible, state"
        ") VALUES (?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(account_id, remote_id, started_at) DO UPDATE SET "
        "listened_ms = excluded.listened_ms, eligible = excluded.eligible, "
        "state = CASE WHEN remote_history_reports.state IN ('sent', 'failed') "
        "THEN remote_history_reports.state ELSE excluded.state END;"
    );
    if (!upsert.valid()) {
        return failure(upsert.error());
    }
    upsert.bind(1, sessionAccountId)
        .bind(2, remoteId)
        .bind(3, startedAtMs)
        .bind(4, listenedMs)
        .bind(5, eligible ? 1 : 0)
        .bind(6, state);
    if (upsert.step() != SQLITE_DONE) {
        return failure(upsert.error());
    }

    Statement lookup(
        db,
        "SELECT id FROM remote_history_reports WHERE account_id = ? AND remote_id = ? AND "
        "started_at = ?;"
    );
    if (!lookup.valid()) {
        return failure(lookup.error());
    }
    lookup.bind(1, sessionAccountId).bind(2, remoteId).bind(3, startedAtMs);
    if (lookup.step() != SQLITE_ROW) {
        return failure(lookup.error());
    }
    return lookup.columnInt(0);
}

Outcome<void> RemoteAccountService::submitHistoryReport(RemoteAccountDeps deps, int64_t reportId) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    {
        auto setting = deps.library().getSetting("remote_history_enabled");
        if (!setting.has_value() || !setting->has_value() || **setting != "1") {
            return failure("history reporting is disabled in Settings");
        }
    }
    std::string remoteId;
    int64_t listenedMs = 0;
    {
        auto& db = deps.library().database();
        Statement statement(
            db,
            "SELECT remote_id, listened_ms, eligible, state FROM remote_history_reports "
            "WHERE id = ? AND account_id = ?;"
        );
        if (!statement.valid()) {
            return failure(statement.error());
        }
        statement.bind(1, reportId).bind(2, sessionAccountId);
        if (statement.step() != SQLITE_ROW) {
            return failure("history report not found");
        }
        remoteId = statement.columnText(0);
        listenedMs = statement.columnInt(1);
        const bool eligible = statement.columnInt(2) != 0;
        const auto state = statement.columnText(3);
        if (!eligible || state != "pending") {
            return failure("history report is not eligible or already submitted");
        }
    }

    auto auth = activeAuth(deps);
    if (!auth.has_value()) {
        return std::unexpected(auth.error());
    }
    YouTubeMusicClient client(http, config, *auth);
    auto result = client.reportListening(remoteId, listenedMs);

    {
        auto& db = deps.library().database();
        Statement update(
            db,
            "UPDATE remote_history_reports SET state = ? WHERE id = ? AND account_id = ? AND state "
            "= "
            "'pending';"
        );
        if (update.valid()) {
            update.bind(1, result.has_value() ? "sent" : "failed")
                .bind(2, reportId)
                .bind(3, sessionAccountId);
            update.step();
        }
    }
    return result;
}

Outcome<void> RemoteAccountService::retryHistoryReport(RemoteAccountDeps deps, int64_t reportId) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    {
        auto setting = deps.library().getSetting("remote_history_enabled");
        if (!setting.has_value() || !setting->has_value() || **setting != "1") {
            return failure("history reporting is disabled in Settings");
        }
    }
    {
        auto& db = deps.library().database();
        Statement reset(
            db,
            "UPDATE remote_history_reports SET state = 'pending' "
            "WHERE id = ? AND account_id = ? AND state = 'failed';"
        );
        if (!reset.valid()) {
            return failure(reset.error());
        }
        reset.bind(1, reportId).bind(2, sessionAccountId);
        if (reset.step() != SQLITE_DONE) {
            return failure(reset.error());
        }
        if (db.changedRows() == 0) {
            return failure("history report is not failed");
        }
    }
    return submitHistoryReport(deps, reportId);
}

std::vector<RemoteHistoryReport>
RemoteAccountService::historyReports(RemoteAccountDeps deps) const {
    std::vector<RemoteHistoryReport> reports;
    if (sessionAccountId.empty()) {
        return reports;
    }
    auto& db = deps.library().database();
    Statement statement(
        db,
        "SELECT id, remote_id, started_at, listened_ms, eligible, state FROM "
        "remote_history_reports "
        "WHERE account_id = ? ORDER BY id DESC;"
    );
    if (!statement.valid()) {
        return reports;
    }
    statement.bind(1, sessionAccountId);
    while (statement.step() == SQLITE_ROW) {
        RemoteHistoryReport report;
        report.id = statement.columnInt(0);
        report.remoteId = statement.columnText(1);
        report.startedAtMs = statement.columnInt(2);
        report.listenedMs = statement.columnInt(3);
        report.eligible = statement.columnInt(4) != 0;
        report.state = statement.columnText(5);
        reports.push_back(std::move(report));
    }
    return reports;
}

Outcome<void> RemoteAccountService::discardPendingHistory(RemoteAccountDeps deps) {
    if (sessionAccountId.empty()) {
        return {};
    }
    auto& db = deps.library().database();
    Statement statement(
        db,
        "DELETE FROM remote_history_reports "
        "WHERE account_id = ? AND state != 'sent';"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, sessionAccountId);
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return {};
}

}
