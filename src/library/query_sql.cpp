#include "library/query_sql.hpp"

#include <cctype>
#include <variant>

namespace mote {

namespace {

std::string buildFtsExpression(const std::string& input) {
    std::string expression;
    std::string token;
    const auto flush = [&]() {
        if (token.empty()) {
            return;
        }
        if (token.size() > 64) {
            token.resize(64);
        }
        if (!expression.empty()) {
            expression.push_back(' ');
        }
        expression.push_back('"');
        for (const auto character : token) {
            if (character == '"') {
                expression += "\"\"";
            } else {
                expression.push_back(character);
            }
        }
        expression += "\"*";
        token.clear();
    };

    for (const auto raw : input) {
        const auto character = static_cast<unsigned char>(raw);
        if (std::isalnum(character) || character >= 0x80) {
            token.push_back(raw);
        } else {
            flush();
        }
    }
    flush();
    return expression;
}

}

QuerySql buildTrackQuerySql(const TrackQuery& query) {
    QuerySql sql;
    const std::string columns = " FROM tracks t LEFT JOIN artwork a ON a.id = t.artwork_id";

    switch (query.kind) {
    case TrackListKind::AllTracks: {
        sql.from = columns;
        sql.where = "1 = 1";
        sql.orderExpression =
            "t.artist COLLATE NOCASE, t.album COLLATE NOCASE, t.disc_no, t.track_no, "
            "t.title COLLATE NOCASE";
        break;
    }
    case TrackListKind::Album: {
        sql.from = columns;
        sql.where = "t.album = ? COLLATE NOCASE AND t.artist = ? COLLATE NOCASE";
        sql.orderExpression = "t.disc_no, t.track_no, t.title COLLATE NOCASE";
        sql.bindings.emplace_back(query.value);
        sql.bindings.emplace_back(query.value2);
        break;
    }
    case TrackListKind::Artist: {
        sql.from = columns;
        sql.where = "t.artist = ? COLLATE NOCASE";
        sql.orderExpression =
            "t.album COLLATE NOCASE, t.disc_no, t.track_no, t.title COLLATE NOCASE";
        sql.bindings.emplace_back(query.value);
        break;
    }
    case TrackListKind::Playlist: {
        sql.from = " FROM playlist_tracks pt JOIN tracks t ON t.id = pt.track_id "
                   "LEFT JOIN artwork a ON a.id = t.artwork_id";
        sql.where = "pt.playlist_id = ?";
        sql.orderExpression = "pt.position";
        sql.bindings.emplace_back(query.playlistId);
        break;
    }
    case TrackListKind::Favorites: {
        sql.from = " FROM favorites f JOIN tracks t ON t.id = f.track_id "
                   "LEFT JOIN artwork a ON a.id = t.artwork_id";
        sql.where = "1 = 1";
        sql.orderExpression = "f.added_at DESC, t.title COLLATE NOCASE";
        break;
    }
    case TrackListKind::History: {
        sql.from = " FROM (SELECT track_id, MAX(played_at) AS last_played FROM history GROUP BY "
                   "track_id) h "
                   "JOIN tracks t ON t.id = h.track_id LEFT JOIN artwork a ON a.id = t.artwork_id";
        sql.where = "1 = 1";
        sql.orderExpression = "h.last_played DESC";
        break;
    }
    case TrackListKind::Search: {
        const auto expression = buildFtsExpression(query.value);
        sql.from = " FROM tracks_fts f JOIN tracks t ON t.id = f.rowid "
                   "LEFT JOIN artwork a ON a.id = t.artwork_id";
        if (expression.empty()) {
            sql.where = "0 = 1";
        } else {
            sql.where = "tracks_fts MATCH ?";
            sql.bindings.emplace_back(expression);
        }
        sql.orderExpression = "f.rank, t.title COLLATE NOCASE";
        break;
    }
    }

    return sql;
}

void bindQuerySql(Statement& statement, const QuerySql& sql) {
    int index = 1;
    for (const auto& binding : sql.bindings) {
        if (std::holds_alternative<std::string>(binding)) {
            statement.bind(index, std::get<std::string>(binding));
        } else {
            statement.bind(index, std::get<int64_t>(binding));
        }
        ++index;
    }
}

}
