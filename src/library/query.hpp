#pragma once

#include "library/database.hpp"
#include "library/models.hpp"

#include <string>
#include <variant>
#include <vector>

namespace mote {

struct QuerySql {
    std::string from;
    std::string where;
    std::string orderExpression;
    std::vector<std::variant<int64_t, std::string>> bindings;
};

QuerySql buildTrackQuerySql(const TrackQuery& query);
void bindQuerySql(Statement& statement, const QuerySql& sql);

}
