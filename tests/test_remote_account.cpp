#ifndef _WIN32

#include "local_http_server.hpp"
#include "remote/account_service.hpp"
#include "test_framework.hpp"
#include <sqlite3.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <thread>

using namespace mote;
using mote::test::LocalHttpServer;

namespace {

class MemoryCredentialStore final : public CredentialStore {
  public:
    Outcome<void> store(
        const std::string& service,
        const std::string& account,
        std::string_view secret
    ) override {
        values[service + "/" + account] = std::string(secret);
        return {};
    }

    Outcome<std::optional<std::string>>
    load(const std::string& service, const std::string& account) override {
        const auto key = service + "/" + account;
        if (values.count(key) == 0) {
            return std::optional<std::string>();
        }
        return std::optional<std::string>(values.at(key));
    }

    Outcome<void> erase(const std::string& service, const std::string& account) override {
        values.erase(service + "/" + account);
        return {};
    }

    std::map<std::string, std::string> values;
};

__unsafe std::string tempDirForAccount() {
    const auto path = std::filesystem::temp_directory_path() / "mote-account-test";
    std::error_code error;
    std::filesystem::remove_all(path, error);
    std::filesystem::create_directories(path, error);
    return path.string();
}

__unsafe void sleepShort() {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
}

}

MOTE_TEST(account_cache_scoped_bounded_and_expires) {
    const auto dir = tempDirForAccount();
    auto libResult = Library::open(dir + "/library.db");
    MOTE_REQUIRE(libResult.has_value());
    auto library = std::move(*libResult);
    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = "http://127.0.0.1:1";
    auto store = std::make_unique<MemoryCredentialStore>();
    auto* storePtr = store.get();
    RemoteAccountService service(library, http, config, *store);
    MOTE_REQUIRE(
        service.signIn(RemoteAccountDeps{library, *store}, "alice", "Alice", "token-a").has_value()
    );
    MOTE_CHECK(storePtr->values.count("ytmusic/alice") == 1);
    auto session = service.session();
    MOTE_REQUIRE(session.has_value());
    MOTE_CHECK_EQ(session->accountId, std::string("alice"));
    MOTE_CHECK_EQ(session->displayName, std::string("Alice"));

    MOTE_REQUIRE(
        service
            .putCache(RemoteAccountDeps{library, *store}, "search", "lanterns", "payload-1", 60000)
            .has_value()
    );
    auto cached = service.getCache(RemoteAccountDeps{library, *store}, "search", "lanterns", 0);
    MOTE_REQUIRE(cached.has_value());
    MOTE_CHECK(cached->has_value());
    MOTE_CHECK_EQ(cached->value(), std::string("payload-1"));
    auto other = service.getCache(RemoteAccountDeps{library, *store}, "search", "missing", 0);
    MOTE_REQUIRE(other.has_value());
    MOTE_CHECK(!other->has_value());

    MOTE_REQUIRE(
        service.putCache(RemoteAccountDeps{library, *store}, "tiny", "short", "x", 1).has_value()
    );
    sleepShort();
    auto expired = service.getCache(RemoteAccountDeps{library, *store}, "tiny", "short", 0);
    MOTE_REQUIRE(expired.has_value());
    MOTE_CHECK(!expired->has_value());

    const std::string big(100 * 1024, 'z');
    for (int i = 0; i < 6; ++i) {
        MOTE_REQUIRE(service
                         .putCache(
                             RemoteAccountDeps{library, *store},
                             "bulk",
                             "k" + std::to_string(i),
                             big,
                             60000
                         )
                         .has_value());
    }
    auto bytes = service.cacheBytes(RemoteAccountDeps{library, *store});
    MOTE_REQUIRE(bytes.has_value());
    MOTE_CHECK(*bytes <= 512 * 1024);
    auto evicted = service.getCache(RemoteAccountDeps{library, *store}, "bulk", "k0", 0);
    MOTE_REQUIRE(evicted.has_value());
    MOTE_CHECK(!evicted->has_value());
    auto latest = service.getCache(RemoteAccountDeps{library, *store}, "bulk", "k5", 0);
    MOTE_REQUIRE(latest.has_value());
    MOTE_CHECK(latest->has_value());

    MOTE_CHECK(!service.putCache(RemoteAccountDeps{library, *store}, "", "k", "v", 1).has_value());
    MOTE_CHECK(!service
                    .putCache(
                        RemoteAccountDeps{library, *store},
                        "kind",
                        "k",
                        std::string(300 * 1024, 'x'),
                        1000
                    )
                    .has_value());

    MOTE_REQUIRE(service.signOut(RemoteAccountDeps{library, *store}).has_value());
    MOTE_CHECK(!service.session().has_value());
    MOTE_CHECK(storePtr->values.empty());
    MOTE_CHECK(!service.getCache(RemoteAccountDeps{library, *store}, "bulk", "k5", 0).has_value());

    std::filesystem::remove_all(dir);
}

MOTE_TEST(account_operations_retry_without_duplicates_and_switch_isolation) {
    const auto dir = tempDirForAccount();
    auto libResult = Library::open(dir + "/library.db");
    MOTE_REQUIRE(libResult.has_value());
    auto library = std::move(*libResult);

    std::atomic<int> likeFailuresRemaining{1};
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&likeFailuresRemaining](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/like/like", 0) == 0) {
            if (likeFailuresRemaining.exchange(likeFailuresRemaining.load() > 0 ? 0 : 0) > 0) {
                response.status = 503;
            }
            response.body = "{}";
        } else if (request.target.rfind("/youtubei/v1/account/account_menu", 0) == 0) {
            const auto auth = request.headers.count("authorization") > 0
                ? request.headers.at("authorization")
                : std::string();
            if (auth == "Bearer token-a") {
                response.body =
                    R"({"contents":{"accountSettings":{"accountId":"alice","accountName":"Alice"}}})";
            } else if (auth == "Bearer token-b") {
                response.body =
                    R"({"contents":{"accountSettings":{"accountId":"bob","accountName":"Bob"}}})";
            } else {
                response.status = 401;
            }
        } else if (request.target.rfind("/youtubei/v1/", 0) == 0) {
            response.body = "{}";
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    auto store = std::make_unique<MemoryCredentialStore>();
    auto* storePtr = store.get();
    RemoteAccountService service(library, http, config, *store);

    MOTE_REQUIRE(
        service.signIn(RemoteAccountDeps{library, *store}, "alice", "Alice", "token-a").has_value()
    );
    auto account = service.fetchAccount(RemoteAccountDeps{library, *store});
    MOTE_REQUIRE(account.has_value());
    MOTE_CHECK_EQ(account->id, std::string("alice"));

    MOTE_CHECK(!service.setLiked(RemoteAccountDeps{library, *store}, "vid1", true).has_value());
    MOTE_CHECK(
        !service.operationState(RemoteAccountDeps{library, *store}, "like", "vid1").has_value()
    );
    MOTE_REQUIRE(library.setSetting("remote_edit_enabled", "1").has_value());

    auto failedLike = service.setLiked(RemoteAccountDeps{library, *store}, "vid1", true);
    MOTE_CHECK(!failedLike.has_value());
    auto state = service.operationState(RemoteAccountDeps{library, *store}, "like", "vid1");
    MOTE_REQUIRE(state.has_value());
    MOTE_CHECK_EQ(state->state, std::string("failed"));
    MOTE_CHECK_EQ(state->attempts, 1);
    const auto operationId = state->id;

    MOTE_REQUIRE(
        service.retryOperation(RemoteAccountDeps{library, *store}, operationId).has_value()
    );
    auto confirmed = service.operationState(RemoteAccountDeps{library, *store}, "like", "vid1");
    MOTE_REQUIRE(confirmed.has_value());
    MOTE_CHECK_EQ(confirmed->state, std::string("confirmed"));
    MOTE_CHECK_EQ(confirmed->attempts, 2);
    MOTE_CHECK_EQ(confirmed->id, operationId);

    auto countOps = [&library]() {
        Statement statement(library.database(), "SELECT COUNT(*) FROM remote_pending_ops;");
        if (!statement.valid() || statement.step() != SQLITE_ROW) {
            return int64_t(-1);
        }
        return statement.columnInt(0);
    };
    MOTE_CHECK_EQ(countOps(), int64_t(1));

    MOTE_REQUIRE(
        service.addTrackToPlaylist(RemoteAccountDeps{library, *store}, "PL1", "vid2").has_value()
    );
    MOTE_REQUIRE(service.removeTrackFromPlaylist(RemoteAccountDeps{library, *store}, "PL1", "vid2")
                     .has_value());
    MOTE_REQUIRE(service.deletePlaylist(RemoteAccountDeps{library, *store}, "PL1").has_value());
    auto operationList = service.operations(RemoteAccountDeps{library, *store}, 20);
    MOTE_REQUIRE(operationList.size() == 4);
    MOTE_CHECK_EQ(operationList[0].kind, std::string("playlist_delete"));
    MOTE_CHECK_EQ(operationList[1].kind, std::string("playlist_remove"));
    MOTE_CHECK_EQ(operationList[2].kind, std::string("playlist_add"));
    MOTE_CHECK_EQ(operationList[3].kind, std::string("like"));
    for (const auto& operation : operationList) {
        MOTE_CHECK_EQ(operation.state, std::string("confirmed"));
        MOTE_CHECK(operation.createdAtMs > 0);
    }
    MOTE_CHECK_EQ(operationList[3].payload, std::string("1"));
    auto limitedOperations = service.operations(RemoteAccountDeps{library, *store}, 2);
    MOTE_REQUIRE(limitedOperations.size() == 2);
    MOTE_CHECK_EQ(limitedOperations[0].kind, std::string("playlist_delete"));
    MOTE_REQUIRE(service
                     .putCache(RemoteAccountDeps{library, *store}, "page", "x", "alice-data", 60000)
                     .has_value());
    auto historyId = service.recordListening(
        RemoteAccountDeps{library, *store},
        "vid1",
        1000,
        120000,
        60000,
        false
    );
    MOTE_CHECK(historyId.has_value());

    MOTE_REQUIRE(
        service.signIn(RemoteAccountDeps{library, *store}, "bob", "Bob", "token-b").has_value()
    );
    MOTE_CHECK(!storePtr->values.count("ytmusic/alice"));
    MOTE_CHECK_EQ(storePtr->values["ytmusic/bob"], std::string("token-b"));
    MOTE_CHECK(
        !service.operationState(RemoteAccountDeps{library, *store}, "like", "vid1").has_value()
    );
    MOTE_CHECK(service.operations(RemoteAccountDeps{library, *store}, 20).empty());
    auto bobCache = service.getCache(RemoteAccountDeps{library, *store}, "page", "x", 0);
    MOTE_REQUIRE(bobCache.has_value());
    MOTE_CHECK(!bobCache->has_value());
    MOTE_CHECK_EQ(countOps(), int64_t(0));
    auto bobAccount = service.fetchAccount(RemoteAccountDeps{library, *store});
    MOTE_REQUIRE(bobAccount.has_value());
    MOTE_CHECK_EQ(bobAccount->id, std::string("bob"));

    const auto requests = server.requests();
    int likeRequests = 0;
    std::string addAction;
    for (const auto& request : requests) {
        if (request.target.rfind("/youtubei/v1/like/like", 0) == 0) {
            ++likeRequests;
        }
        if (request.target.rfind("/youtubei/v1/browse/edit_playlist", 0) == 0 &&
            request.body.find("ACTION_ADD_VIDEO") != std::string::npos) {
            addAction = request.body;
        }
    }
    MOTE_CHECK_EQ(likeRequests, 2);
    MOTE_CHECK(addAction.find("\"addedVideoId\":\"vid2\"") != std::string::npos);

    MOTE_REQUIRE(service.signOut(RemoteAccountDeps{library, *store}).has_value());
    MOTE_CHECK(storePtr->values.empty());
    server.stop();
    std::filesystem::remove_all(dir);
}

MOTE_TEST(account_playlist_create_operations_and_retry) {
    const auto dir = tempDirForAccount();
    auto libResult = Library::open(dir + "/library.db");
    MOTE_REQUIRE(libResult.has_value());
    auto library = std::move(*libResult);

    std::atomic<int> createRequests{0};
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&createRequests](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/account/account_menu", 0) == 0) {
            response.body =
                R"({"contents":{"accountSettings":{"accountId":"alice","accountName":"Alice"}}})";
        } else if (request.target.rfind("/youtubei/v1/playlist/create", 0) == 0) {
            const auto attempt = createRequests.fetch_add(1);
            if (attempt == 0) {
                response.status = 503;
                response.body = "{}";
            } else {
                response.body = R"({"playlistId":"PLcreated"})";
            }
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    auto store = std::make_unique<MemoryCredentialStore>();
    RemoteAccountService service(library, http, config, *store);
    MOTE_REQUIRE(
        service.signIn(RemoteAccountDeps{library, *store}, "alice", "Alice", "token-a").has_value()
    );

    auto gated = service.createPlaylist(RemoteAccountDeps{library, *store}, "Road mix");
    MOTE_REQUIRE(!gated.has_value());
    MOTE_CHECK(gated.error().message.find("disabled") != std::string::npos);
    MOTE_CHECK(service.operations(RemoteAccountDeps{library, *store}, 10).empty());
    MOTE_CHECK_EQ(server.requests().size(), size_t(0));

    MOTE_REQUIRE(library.setSetting("remote_edit_enabled", "1").has_value());
    auto failed = service.createPlaylist(RemoteAccountDeps{library, *store}, "Road mix");
    MOTE_REQUIRE(!failed.has_value());
    auto failedOperations = service.operations(RemoteAccountDeps{library, *store}, 10);
    MOTE_REQUIRE(failedOperations.size() == 1);
    const auto failedId = failedOperations[0].id;
    MOTE_CHECK_EQ(failedOperations[0].kind, std::string("playlist_create"));
    MOTE_CHECK_EQ(failedOperations[0].targetId, std::string());
    MOTE_CHECK_EQ(failedOperations[0].payload, std::string("Road mix"));
    MOTE_CHECK_EQ(failedOperations[0].state, std::string("failed"));
    MOTE_CHECK_EQ(failedOperations[0].attempts, 1);
    MOTE_CHECK(failedOperations[0].lastError.find("503") != std::string::npos);
    MOTE_CHECK(failedOperations[0].createdAtMs > 0);

    MOTE_REQUIRE(service.retryOperation(RemoteAccountDeps{library, *store}, failedId).has_value());
    auto confirmed =
        service.operationState(RemoteAccountDeps{library, *store}, "playlist_create", "PLcreated");
    MOTE_REQUIRE(confirmed.has_value());
    MOTE_CHECK_EQ(confirmed->id, failedId);
    MOTE_CHECK_EQ(confirmed->state, std::string("confirmed"));
    MOTE_CHECK_EQ(confirmed->attempts, 2);
    MOTE_CHECK_EQ(confirmed->payload, std::string("Road mix"));
    MOTE_CHECK(confirmed->lastError.empty());

    auto created = service.createPlaylist(RemoteAccountDeps{library, *store}, "Desk mix");
    MOTE_REQUIRE(created.has_value());
    MOTE_CHECK_EQ(*created, std::string("PLcreated"));
    auto allOperations = service.operations(RemoteAccountDeps{library, *store}, 10);
    MOTE_REQUIRE(allOperations.size() == 2);
    MOTE_CHECK_EQ(allOperations[0].payload, std::string("Desk mix"));
    MOTE_CHECK_EQ(allOperations[0].state, std::string("confirmed"));
    MOTE_CHECK_EQ(allOperations[1].id, failedId);

    MOTE_CHECK(!service.createPlaylist(RemoteAccountDeps{library, *store}, "   ").has_value());
    MOTE_CHECK(
        !service.createPlaylist(RemoteAccountDeps{library, *store}, "bad\ntitle").has_value()
    );
    MOTE_CHECK_EQ(service.operations(RemoteAccountDeps{library, *store}, 10).size(), size_t(2));
    MOTE_CHECK_EQ(createRequests.load(), 3);

    const auto requests = server.requests();
    int createBodies = 0;
    for (const auto& request : requests) {
        if (request.target.rfind("/youtubei/v1/playlist/create", 0) == 0) {
            ++createBodies;
            MOTE_CHECK(request.body.find("\"privacyStatus\":\"PRIVATE\"") != std::string::npos);
            if (createBodies == 2) {
                MOTE_CHECK(request.body.find("\"title\":\"Road mix\"") != std::string::npos);
            } else if (createBodies == 3) {
                MOTE_CHECK(request.body.find("\"title\":\"Desk mix\"") != std::string::npos);
            }
        }
    }
    MOTE_CHECK_EQ(createBodies, 3);

    {
        Statement insert(
            library.database(),
            "INSERT INTO remote_pending_ops(account_id, kind, target_id, payload, state, attempts, "
            "created_at) VALUES ('alice', 'playlist_add', 'PLpending', 'vid9', 'pending', 0, "
            "12345);"
        );
        MOTE_REQUIRE(insert.valid());
        MOTE_CHECK_EQ(insert.step(), SQLITE_DONE);
    }
    auto operationsWithPending = service.operations(RemoteAccountDeps{library, *store}, 20);
    MOTE_REQUIRE(operationsWithPending.size() == 3);
    MOTE_CHECK_EQ(operationsWithPending[0].state, std::string("pending"));
    MOTE_CHECK_EQ(operationsWithPending[0].kind, std::string("playlist_add"));
    MOTE_CHECK_EQ(operationsWithPending[0].targetId, std::string("PLpending"));
    MOTE_CHECK_EQ(operationsWithPending[0].payload, std::string("vid9"));

    MOTE_REQUIRE(service.signOut(RemoteAccountDeps{library, *store}).has_value());
    MOTE_CHECK(service.operations(RemoteAccountDeps{library, *store}, 10).empty());
    server.stop();
    std::filesystem::remove_all(dir);
}

MOTE_TEST(account_library_and_subscription_operations) {
    const auto dir = tempDirForAccount();
    auto libResult = Library::open(dir + "/library.db");
    MOTE_REQUIRE(libResult.has_value());
    auto library = std::move(*libResult);

    std::atomic<int> libraryFailures{1};
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&libraryFailures](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/account/account_menu", 0) == 0) {
            response.body =
                R"({"contents":{"accountSettings":{"accountId":"alice","accountName":"Alice"}}})";
        } else if (request.target.rfind("/youtubei/v1/like/like", 0) == 0) {
            if (request.body.find("\"playlistId\":\"OLAK5uy_saved\"") != std::string::npos &&
                libraryFailures.load() > 0) {
                libraryFailures.store(0);
                response.status = 503;
                response.body = "{}";
            } else {
                response.body = "{}";
            }
        } else if (
            request.target.rfind("/youtubei/v1/like/removelike", 0) == 0 ||
            request.target.rfind("/youtubei/v1/subscription/", 0) == 0
        ) {
            response.body = "{}";
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    auto store = std::make_unique<MemoryCredentialStore>();
    RemoteAccountService service(library, http, config, *store);
    MOTE_REQUIRE(
        service.signIn(RemoteAccountDeps{library, *store}, "alice", "Alice", "token-a").has_value()
    );

    MOTE_CHECK(!service
                    .setLibraryItemSaved(RemoteAccountDeps{library, *store}, "OLAK5uy_saved", true)
                    .has_value());
    MOTE_CHECK(!service.setArtistSubscribed(RemoteAccountDeps{library, *store}, "UCartist", true)
                    .has_value());
    MOTE_CHECK(service.operations(RemoteAccountDeps{library, *store}, 10).empty());
    MOTE_CHECK_EQ(server.requests().size(), size_t(0));

    MOTE_REQUIRE(library.setSetting("remote_edit_enabled", "1").has_value());
    auto failed =
        service.setLibraryItemSaved(RemoteAccountDeps{library, *store}, "OLAK5uy_saved", true);
    MOTE_REQUIRE(!failed.has_value());
    auto failedState =
        service.operationState(RemoteAccountDeps{library, *store}, "library", "OLAK5uy_saved");
    MOTE_REQUIRE(failedState.has_value());
    MOTE_CHECK_EQ(failedState->state, std::string("failed"));
    MOTE_CHECK_EQ(failedState->payload, std::string("1"));
    MOTE_CHECK_EQ(failedState->attempts, 1);
    MOTE_CHECK(failedState->lastError.find("503") != std::string::npos);
    const auto libraryOperationId = failedState->id;
    MOTE_REQUIRE(
        service.retryOperation(RemoteAccountDeps{library, *store}, libraryOperationId).has_value()
    );
    auto confirmed =
        service.operationState(RemoteAccountDeps{library, *store}, "library", "OLAK5uy_saved");
    MOTE_REQUIRE(confirmed.has_value());
    MOTE_CHECK_EQ(confirmed->state, std::string("confirmed"));
    MOTE_CHECK_EQ(confirmed->attempts, 2);

    MOTE_REQUIRE(
        service.setLibraryItemSaved(RemoteAccountDeps{library, *store}, "OLAK5uy_saved", false)
            .has_value()
    );
    MOTE_REQUIRE(service.setArtistSubscribed(RemoteAccountDeps{library, *store}, "UCartist", true)
                     .has_value());
    MOTE_REQUIRE(service.setArtistSubscribed(RemoteAccountDeps{library, *store}, "UCartist", false)
                     .has_value());
    auto operations = service.operations(RemoteAccountDeps{library, *store}, 20);
    MOTE_REQUIRE(operations.size() == 4);
    MOTE_CHECK_EQ(operations[0].kind, std::string("subscription"));
    MOTE_CHECK_EQ(operations[0].payload, std::string("0"));
    MOTE_CHECK_EQ(operations[1].kind, std::string("subscription"));
    MOTE_CHECK_EQ(operations[1].payload, std::string("1"));
    MOTE_CHECK_EQ(operations[2].kind, std::string("library"));
    MOTE_CHECK_EQ(operations[2].payload, std::string("0"));
    MOTE_CHECK_EQ(operations[3].kind, std::string("library"));
    MOTE_CHECK_EQ(operations[3].payload, std::string("1"));
    for (const auto& operation : operations) {
        MOTE_CHECK_EQ(operation.state, std::string("confirmed"));
    }

    int libraryBodies = 0;
    int subscriptionBodies = 0;
    for (const auto& request : server.requests()) {
        if (request.target.rfind("/youtubei/v1/like/", 0) == 0 &&
            request.body.find("playlistId") != std::string::npos) {
            ++libraryBodies;
            MOTE_CHECK(request.body.find("OLAK5uy_saved") != std::string::npos);
        }
        if (request.target.rfind("/youtubei/v1/subscription/", 0) == 0) {
            ++subscriptionBodies;
            MOTE_CHECK(request.body.find("\"channelIds\":[\"UCartist\"]") != std::string::npos);
        }
    }
    MOTE_CHECK_EQ(libraryBodies, 3);
    MOTE_CHECK_EQ(subscriptionBodies, 2);

    server.stop();
    std::filesystem::remove_all(dir);
}

MOTE_TEST(account_edit_gate_and_discard_pending_operations) {
    const auto dir = tempDirForAccount();
    auto libResult = Library::open(dir + "/library.db");
    MOTE_REQUIRE(libResult.has_value());
    auto library = std::move(*libResult);

    LocalHttpServer server;
    MOTE_REQUIRE(server.start([](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/account/account_menu", 0) == 0) {
            response.body =
                R"({"contents":{"accountSettings":{"accountId":"alice","accountName":"Alice"}}})";
        } else if (request.target.rfind("/youtubei/v1/like/like", 0) == 0) {
            response.status = 503;
            response.body = "{}";
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    auto store = std::make_unique<MemoryCredentialStore>();
    RemoteAccountService service(library, http, config, *store);
    MOTE_REQUIRE(
        service.signIn(RemoteAccountDeps{library, *store}, "alice", "Alice", "token-a").has_value()
    );

    auto disabled = service.setLiked(RemoteAccountDeps{library, *store}, "vid1", true);
    MOTE_REQUIRE(!disabled.has_value());
    MOTE_CHECK(disabled.error().message.find("disabled") != std::string::npos);
    MOTE_CHECK(
        !service.addTrackToPlaylist(RemoteAccountDeps{library, *store}, "PL1", "vid1").has_value()
    );
    MOTE_CHECK(!service.removeTrackFromPlaylist(RemoteAccountDeps{library, *store}, "PL1", "vid1")
                    .has_value());
    MOTE_CHECK(!service.deletePlaylist(RemoteAccountDeps{library, *store}, "PL1").has_value());
    MOTE_CHECK(!service.createPlaylist(RemoteAccountDeps{library, *store}, "Mix").has_value());
    MOTE_CHECK(!service
                    .setLibraryItemSaved(RemoteAccountDeps{library, *store}, "OLAK5uy_saved", true)
                    .has_value());
    MOTE_CHECK(!service.setArtistSubscribed(RemoteAccountDeps{library, *store}, "UCartist", true)
                    .has_value());
    MOTE_CHECK_EQ(server.requests().size(), size_t(0));

    MOTE_REQUIRE(library.setSetting("remote_edit_enabled", "1").has_value());
    MOTE_CHECK(!service.setLiked(RemoteAccountDeps{library, *store}, "vid1", true).has_value());
    auto failed = service.operationState(RemoteAccountDeps{library, *store}, "like", "vid1");
    MOTE_REQUIRE(failed.has_value());
    MOTE_CHECK_EQ(failed->state, std::string("failed"));
    MOTE_REQUIRE(library.setSetting("remote_edit_enabled", "0").has_value());
    MOTE_CHECK(!service.retryOperation(RemoteAccountDeps{library, *store}, failed->id).has_value());
    MOTE_CHECK_EQ(server.requests().size(), size_t(1));
    MOTE_REQUIRE(service.discardPendingEdits(RemoteAccountDeps{library, *store}).has_value());
    MOTE_CHECK(
        !service.operationState(RemoteAccountDeps{library, *store}, "like", "vid1").has_value()
    );
    Statement count(library.database(), "SELECT COUNT(*) FROM remote_pending_ops;");
    MOTE_REQUIRE(count.valid() && count.step() == SQLITE_ROW);
    MOTE_CHECK_EQ(count.columnInt(0), int64_t(0));

    server.stop();
    std::filesystem::remove_all(dir);
}

MOTE_TEST(account_history_eligibility_and_no_duplicate_submission) {
    const auto dir = tempDirForAccount();
    auto libResult = Library::open(dir + "/library.db");
    MOTE_REQUIRE(libResult.has_value());
    auto library = std::move(*libResult);

    MOTE_CHECK(!RemoteAccountService::historyEligible(0, 200000));
    MOTE_CHECK(!RemoteAccountService::historyEligible(29999, 200000));
    MOTE_CHECK(RemoteAccountService::historyEligible(30000, 200000));
    MOTE_CHECK(!RemoteAccountService::historyEligible(5999, 12000));
    MOTE_CHECK(RemoteAccountService::historyEligible(6000, 12000));
    MOTE_CHECK(!RemoteAccountService::historyEligible(5000, 0));
    MOTE_CHECK(!RemoteAccountService::historyEligible(205000, 200000));

    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&server](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/player", 0) == 0) {
            response.body = "{\"playbackTracking\":{\"videostatsPlaybackUrl\":{\"baseUrl\":\"" +
                server.baseUrl() + "/videostats/playback?docid=vid4\"}}}";
        } else if (request.target.rfind("/videostats/playback", 0) == 0) {
            response.status = 204;
            response.body.clear();
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig gatedConfig;
    gatedConfig.baseUrl = server.baseUrl();
    auto store = std::make_unique<MemoryCredentialStore>();
    RemoteAccountService gated(library, http, gatedConfig, *store);
    MOTE_REQUIRE(
        gated.signIn(RemoteAccountDeps{library, *store}, "alice", "Alice", "token-a").has_value()
    );
    MOTE_REQUIRE(library.setSetting("remote_history_enabled", "1").has_value());
    auto gatedReport = gated.recordListening(
        RemoteAccountDeps{library, *store},
        "vid1",
        1000,
        200000,
        60000,
        false
    );
    MOTE_REQUIRE(gatedReport.has_value());
    auto gatedReports = gated.historyReports(RemoteAccountDeps{library, *store});
    MOTE_REQUIRE(gatedReports.size() == 1);
    MOTE_CHECK_EQ(gatedReports[0].state, std::string("skipped"));
    MOTE_CHECK(
        !gated.submitHistoryReport(RemoteAccountDeps{library, *store}, *gatedReport).has_value()
    );
    MOTE_REQUIRE(gated.signOut(RemoteAccountDeps{library, *store}).has_value());

    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    config.allowHistoryReporting = true;
    auto store2 = std::make_unique<MemoryCredentialStore>();
    RemoteAccountService service(library, http, config, *store2);
    MOTE_REQUIRE(
        service.signIn(RemoteAccountDeps{library, *store2}, "alice", "Alice", "token-a").has_value()
    );

    MOTE_REQUIRE(
        service.putCache(RemoteAccountDeps{library, *store2}, "page", "x", "cache-data", 60000)
            .has_value()
    );
    auto privateReport = service.recordListening(
        RemoteAccountDeps{library, *store2},
        "vid2",
        2000,
        200000,
        60000,
        true
    );
    MOTE_REQUIRE(privateReport.has_value());
    auto shortReport = service.recordListening(
        RemoteAccountDeps{library, *store2},
        "vid3",
        3000,
        200000,
        10000,
        false
    );
    MOTE_REQUIRE(shortReport.has_value());

    auto early =
        service
            .recordListening(RemoteAccountDeps{library, *store2}, "vid4", 4000, 200000, 0, false);
    MOTE_REQUIRE(early.has_value());
    auto finished = service.recordListening(
        RemoteAccountDeps{library, *store2},
        "vid4",
        4000,
        200000,
        45000,
        false
    );
    MOTE_REQUIRE(finished.has_value());
    MOTE_CHECK_EQ(*early, *finished);

    auto reports = service.historyReports(RemoteAccountDeps{library, *store2});
    MOTE_REQUIRE(reports.size() == 3);
    int eligibleCount = 0;
    for (const auto& report : reports) {
        if (report.remoteId == "vid4") {
            MOTE_CHECK_EQ(report.state, std::string("pending"));
            MOTE_CHECK(report.eligible);
            MOTE_CHECK_EQ(report.listenedMs, int64_t(45000));
            ++eligibleCount;
        } else {
            MOTE_CHECK_EQ(report.state, std::string("skipped"));
            MOTE_CHECK(!report.eligible);
        }
    }
    MOTE_CHECK_EQ(eligibleCount, 1);

    MOTE_REQUIRE(
        service.submitHistoryReport(RemoteAccountDeps{library, *store2}, *finished).has_value()
    );
    auto sentReports = service.historyReports(RemoteAccountDeps{library, *store2});
    MOTE_REQUIRE(sentReports.size() == 3);
    for (const auto& report : sentReports) {
        if (report.remoteId == "vid4") {
            MOTE_CHECK_EQ(report.state, std::string("sent"));
        }
    }
    MOTE_CHECK(
        !service.submitHistoryReport(RemoteAccountDeps{library, *store2}, *finished).has_value()
    );

    auto pendingReport = service.recordListening(
        RemoteAccountDeps{library, *store2},
        "vid5",
        5000,
        200000,
        45000,
        false
    );
    MOTE_REQUIRE(pendingReport.has_value());
    MOTE_REQUIRE(library.setSetting("remote_history_enabled", "0").has_value());
    MOTE_CHECK(!service.submitHistoryReport(RemoteAccountDeps{library, *store2}, *pendingReport)
                    .has_value());
    MOTE_REQUIRE(service.discardPendingHistory(RemoteAccountDeps{library, *store2}).has_value());
    MOTE_REQUIRE(library.setSetting("remote_history_enabled", "1").has_value());
    MOTE_CHECK(!service.submitHistoryReport(RemoteAccountDeps{library, *store2}, *pendingReport)
                    .has_value());
    auto remainingReports = service.historyReports(RemoteAccountDeps{library, *store2});
    MOTE_REQUIRE(remainingReports.size() == 1);
    MOTE_CHECK_EQ(remainingReports[0].remoteId, std::string("vid4"));
    MOTE_CHECK_EQ(remainingReports[0].state, std::string("sent"));

    MOTE_REQUIRE(library.setSetting("remote_history_enabled", "0").has_value());
    auto optedOut = service.recordListening(
        RemoteAccountDeps{library, *store2},
        "vid6",
        6000,
        200000,
        60000,
        false
    );
    MOTE_REQUIRE(optedOut.has_value());
    MOTE_CHECK(
        !service.submitHistoryReport(RemoteAccountDeps{library, *store2}, *optedOut).has_value()
    );
    auto optedOutReports = service.historyReports(RemoteAccountDeps{library, *store2});
    bool sawOptedOut = false;
    for (const auto& report : optedOutReports) {
        if (report.remoteId == "vid6") {
            sawOptedOut = true;
            MOTE_CHECK_EQ(report.state, std::string("skipped"));
            MOTE_CHECK(!report.eligible);
        }
    }
    MOTE_CHECK(sawOptedOut);
    MOTE_REQUIRE(library.setSetting("remote_history_enabled", "1").has_value());

    MOTE_REQUIRE(
        service.putCache(RemoteAccountDeps{library, *store2}, "page", "x", "cache-data", 60000)
            .has_value()
    );
    MOTE_REQUIRE(service.signOut(RemoteAccountDeps{library, *store2}).has_value());

    auto store3 = std::make_unique<MemoryCredentialStore>();
    auto* store3Ptr = store3.get();
    RemoteAccountService service2(library, http, config, *store3);
    MOTE_REQUIRE(service2.signIn(RemoteAccountDeps{library, *store3}, "alice", "Alice", "token-a")
                     .has_value());
    MOTE_REQUIRE(
        service2.putCache(RemoteAccountDeps{library, *store3}, "page", "x", "cache-data", 60000)
            .has_value()
    );
    MOTE_CHECK(service2.historyReports(RemoteAccountDeps{library, *store3}).empty());

    const auto requests = server.requests();
    int reportRequests = 0;
    for (const auto& request : requests) {
        if (request.target.rfind("/videostats/playback", 0) == 0) {
            ++reportRequests;
            MOTE_CHECK(request.target.find("docid=vid4") != std::string::npos);
        }
    }
    MOTE_CHECK_EQ(reportRequests, 1);
    (void)store3Ptr;
    server.stop();
    std::filesystem::remove_all(dir);
}

MOTE_TEST(account_remote_browse_and_stream_visitor_cache) {
    const auto dir = tempDirForAccount();
    auto libResult = Library::open(dir + "/library.db");
    MOTE_REQUIRE(libResult.has_value());
    auto library = std::move(*libResult);

    std::atomic<int> visitorRequests{0};
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&visitorRequests](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/account/account_menu", 0) == 0) {
            response.body =
                R"({"contents":{"accountSettings":{"accountId":"alice","accountName":"Alice"}}})";
        } else if (request.target.rfind("/youtubei/v1/search", 0) == 0) {
            response.body = R"({"contents":{}})";
        } else if (request.target.rfind("/youtubei/v1/browse", 0) == 0) {
            response.body = R"({"contents":{}})";
        } else if (request.target.rfind("/youtubei/v1/visitor_id", 0) == 0) {
            ++visitorRequests;
            response.body = R"({"responseContext":{"visitorData":"visitor-1"}})";
        } else if (request.target.rfind("/youtubei/v1/player", 0) == 0) {
            if (request.body.find("\"visitorData\":\"visitor-1\"") == std::string::npos) {
                response.status = 400;
                response.body = "{}";
            } else {
                response.body =
                    R"({"playabilityStatus":{"status":"OK"},"streamingData":{"adaptiveFormats":[{"itag":251,"mimeType":"audio/webm; codecs=\"opus\"","averageBitrate":132000,"contentLength":"4000000","approxDurationMs":"240000","url":"https://audio.example/opus"}]}})";
            }
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    config.streamBaseUrl = server.baseUrl();
    auto store = std::make_unique<MemoryCredentialStore>();
    RemoteAccountService service(library, http, config, *store);
    MOTE_REQUIRE(
        service.signIn(RemoteAccountDeps{library, *store}, "alice", "Alice", "token-a").has_value()
    );

    auto search =
        service.search(RemoteAccountDeps{library, *store}, "query", RemoteSearchFilter::Songs);
    MOTE_REQUIRE(search.has_value());
    MOTE_CHECK(search->tracks.empty());
    auto liked = service.likedTracks(RemoteAccountDeps{library, *store}, 10);
    MOTE_REQUIRE(liked.has_value());
    MOTE_CHECK(liked->tracks.empty());
    auto lists = service.playlists(RemoteAccountDeps{library, *store});
    MOTE_REQUIRE(lists.has_value());
    MOTE_CHECK(lists->playlists.empty());
    auto albums = service.libraryAlbums(RemoteAccountDeps{library, *store});
    MOTE_REQUIRE(albums.has_value());
    MOTE_CHECK(albums->albums.empty());
    auto artists = service.libraryArtists(RemoteAccountDeps{library, *store});
    MOTE_REQUIRE(artists.has_value());
    MOTE_CHECK(artists->artists.empty());
    auto playlistPage =
        service.playlistTracks(RemoteAccountDeps{library, *store}, "PL1", 10, "next");
    MOTE_REQUIRE(playlistPage.has_value());
    MOTE_CHECK(playlistPage->tracks.empty());
    auto albumPage = service.albumTracks(RemoteAccountDeps{library, *store}, "MPREb_album");
    MOTE_REQUIRE(albumPage.has_value());
    MOTE_CHECK(albumPage->tracks.empty());
    auto artistPage = service.artistTracks(RemoteAccountDeps{library, *store}, "UCartist");
    MOTE_REQUIRE(artistPage.has_value());
    MOTE_CHECK(artistPage->tracks.empty());

    auto first = service.resolveAudioStream("vid1");
    MOTE_REQUIRE(first.has_value());
    MOTE_CHECK_EQ(first->url, std::string("https://audio.example/opus"));
    MOTE_CHECK_EQ(first->contentLength, int64_t(4000000));
    MOTE_CHECK_EQ(first->durationMs, int64_t(240000));
    auto second = service.resolveAudioStream("vid2");
    MOTE_REQUIRE(second.has_value());
    MOTE_CHECK_EQ(visitorRequests.load(), 1);
    server.stop();
    std::filesystem::remove_all(dir);
}

#endif
