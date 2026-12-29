#ifndef _WIN32

#include "audio/decoder.hpp"
#include "audio/playback_engine.hpp"
#include "media/metadata.hpp"
#include "remote/credentials.hpp"
#include "remote/download.hpp"
#include "remote/http/client.hpp"
#include "remote/http/range.hpp"
#include "remote/ytmusic/mod.hpp"
#include "support/http_server.hpp"
#include "support/mod.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

using namespace mote;
using mote::test::LocalHttpServer;

namespace {

constexpr char kSearchResponse[] = R"JSON({
  "contents": {
    "musicShelfRenderer": {
      "contents": [
        {
          "musicResponsiveListItemRenderer": {
            "playlistItemData": {"videoId": "vid1"},
            "flexColumns": [
              {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{"text": "Lanterns Out"}]}}},
              {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [
                {"text": "Ines Valado"}, {"text": " \u2022 "}, {"text": "Slow Harbour"}
              ]}}}
            ],
            "fixedColumns": [
              {"musicResponsiveListItemFixedColumnRenderer": {"text": {"runs": [{"text": "4:08"}]}}}
            ],
            "thumbnail": {"thumbnails": [
              {"url": "https://img.example/small.jpg"},
              {"url": "https://img.example/large.jpg"}
            ]}
          }
        },
        {
          "musicResponsiveListItemRenderer": {
            "playlistItemData": {"videoId": "vid2"},
            "flexColumns": [
              {"musicResponsiveListItemFlexColumnRenderer": {"text": {"simpleText": "Paper Moons"}}},
              {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [
                {"text": "Oda Lindberg"}, {"text": " \u2022 "}, {"text": "Paper Moons"}
              ]}}}
            ],
            "fixedColumns": [
              {"musicResponsiveListItemFixedColumnRenderer": {"text": {"runs": [{"text": "3:21"}]}}}
            ]
          }
        },
        {
          "musicResponsiveListItemRenderer": {
            "playlistItemData": {"videoId": "vid1"},
            "flexColumns": [
              {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{"text": "Duplicate"}]}}}
            ]
          }
        }
      ],
      "continuations": [{"nextContinuationData": {"continuation": "next-token"}}]
    }
  }
})JSON";

constexpr char kPlaylistsResponse[] = R"JSON({
  "contents": {
    "twoColumnBrowseResultsRenderer": {
      "tabs": [{
        "tabRenderer": {
          "content": {
            "sectionListRenderer": {
              "contents": [{
                "gridRenderer": {
                  "items": [
                    {
                      "musicTwoRowItemRenderer": {
                        "title": {"runs": [{"text": "Late drive"}]},
                        "navigationEndpoint": {"browseEndpoint": {"browseId": "VLPL123"}},
                        "subtitle": {"runs": [{"text": "12 songs"}]}
                      }
                    },
                    {
                      "musicTwoRowItemRenderer": {
                        "title": {"runs": [{"text": "Desk work"}]},
                        "navigationEndpoint": {"browseEndpoint": {"browseId": "VLPL456"}}
                      }
                    }
                  ]
                }
              }]
            }
          }
        }
      }]
    }
  }
})JSON";

constexpr char kWatchPlaylistResponse[] = R"JSON({
  "contents": {
    "singleColumnMusicWatchNextResultsRenderer": {
      "tabbedRenderer": {
        "watchNextTabbedResultsRenderer": {
          "tabs": [
            {
              "tabRenderer": {
                "endpoint": {
                  "browseEndpoint": {
                    "browseId": "MPLYt_lyrics_1",
                    "browseEndpointContextSupportedConfigs": {
                      "browseEndpointContextMusicConfig": {
                        "pageType": "MUSIC_PAGE_TYPE_TRACK_LYRICS"
                      }
                    }
                  }
                },
                "content": {
                  "musicQueueRenderer": {
                    "content": {
                      "playlistPanelRenderer": {
                        "contents": [
                          {
                            "playlistPanelVideoRenderer": {
                              "videoId": "vid1",
                              "title": {"runs": [{"text": "Lanterns Out"}]},
                              "longBylineText": {"runs": [
                                {"text": "Ines Valado"},
                                {"text": " \u2022 "},
                                {"text": "Slow Harbour"}
                              ]},
                              "lengthText": {"runs": [{"text": "4:08"}]},
                              "thumbnail": {"thumbnails": [
                                {"url": "https://img.example/watch-small.jpg"},
                                {"url": "https://img.example/watch-large.jpg"}
                              ]}
                            }
                          },
                          {
                            "playlistPanelVideoWrapperRenderer": {
                              "primaryRenderer": {
                                "playlistPanelVideoRenderer": {
                                  "videoId": "vid2",
                                  "title": {"runs": [{"text": "Paper Moons"}]},
                                  "shortBylineText": {"runs": [
                                    {"text": "Oda Lindberg"},
                                    {"text": " \u2022 "},
                                    {"text": "3:21"}
                                  ]}
                                }
                              }
                            }
                          },
                          {
                            "playlistPanelVideoRenderer": {
                              "videoId": "vid3",
                              "title": {"runs": [{"text": "Unavailable"}]},
                              "unplayableText": {"runs": [{"text": "Unavailable"}]}
                            }
                          },
                          {
                            "playlistPanelVideoRenderer": {
                              "videoId": "vid1",
                              "title": {"runs": [{"text": "Duplicate"}]}
                            }
                          }
                        ]
                      }
                    }
                  }
                }
              }
            }
          ]
        }
      }
    }
  }
})JSON";

constexpr char kLyricsResponse[] = R"JSON({
  "contents": {
    "sectionListRenderer": {
      "contents": [
        {
          "musicDescriptionShelfRenderer": {
            "description": {
              "runs": [
                {"text": "First line\n"},
                {"text": "Second line\nThird line"}
              ]
            }
          }
        }
      ]
    }
  }
})JSON";

constexpr char kAlbumSearchResponse[] = R"JSON({
  "contents": {
    "musicShelfRenderer": {
      "contents": [
        {
          "musicResponsiveListItemRenderer": {
            "flexColumns": [
              {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{"text": "Slow Harbour"}]}}},
              {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [
                {"text": "Album"},
                {"text": " \u2022 "},
                {"text": "Ines Valado", "navigationEndpoint": {"browseEndpoint": {"browseId": "UCartist1"}}},
                {"text": " \u2022 "},
                {"text": "2019"}
              ]}}}
            ],
            "thumbnail": {"musicThumbnailRenderer": {"thumbnail": {"thumbnails": [
              {"url": "https://img.example/album-small.jpg"},
              {"url": "https://img.example/album-large.jpg"}
            ]}}},
            "navigationEndpoint": {
              "browseEndpoint": {
                "browseId": "MPREb_album1",
                "browseEndpointContextSupportedConfigs": {
                  "browseEndpointContextMusicConfig": {"pageType": "MUSIC_PAGE_TYPE_ALBUM"}
                }
              }
            },
            "menu": {"menuRenderer": {"items": [
              {"menuNavigationItemRenderer": {"navigationEndpoint": {
                "watchPlaylistEndpoint": {"playlistId": "OLAK5uy_album1"}
              }}}
            ]}}
          }
        }
      ],
      "continuations": [{"nextContinuationData": {"continuation": "album-next"}}]
    }
  }
})JSON";

constexpr char kArtistSearchResponse[] = R"JSON({
  "contents": {
    "musicShelfRenderer": {
      "contents": [
        {
          "musicResponsiveListItemRenderer": {
            "flexColumns": [
              {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{"text": "Ines Valado"}]}}},
              {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{"text": "12.3K subscribers"}]}}}
            ],
            "thumbnail": {"musicThumbnailRenderer": {"thumbnail": {"thumbnails": [
              {"url": "https://img.example/artist.jpg"}
            ]}}},
            "navigationEndpoint": {
              "browseEndpoint": {
                "browseId": "UCartist1",
                "browseEndpointContextSupportedConfigs": {
                  "browseEndpointContextMusicConfig": {"pageType": "MUSIC_PAGE_TYPE_ARTIST"}
                }
              }
            }
          }
        }
      ],
      "continuations": [{"nextContinuationData": {"continuation": "artist-next"}}]
    }
  }
})JSON";

constexpr char kPlaylistSearchResponse[] = R"JSON({
  "contents": {
    "musicShelfRenderer": {
      "contents": [
        {
          "musicResponsiveListItemRenderer": {
            "flexColumns": [
              {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{
                "text": "Road trip",
                "navigationEndpoint": {"browseEndpoint": {"browseId": "VLPL778"}}
              }]}}},
              {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [
                {"text": "Playlist"}, {"text": " \u2022 "}, {"text": "25 songs"}
              ]}}}
            ],
            "thumbnail": {"musicThumbnailRenderer": {"thumbnail": {"thumbnails": [
              {"url": "https://img.example/playlist.jpg"}
            ]}}}
          }
        }
      ],
      "continuations": [{"nextContinuationData": {"continuation": "playlist-next"}}]
    }
  }
})JSON";

constexpr char kLibraryAlbumsResponse[] = R"JSON({
  "contents": {
    "singleColumnBrowseResultsRenderer": {
      "tabs": [{
        "tabRenderer": {
          "content": {
            "sectionListRenderer": {
              "contents": [{
                "gridRenderer": {
                  "items": [
                    {
                      "musicTwoRowItemRenderer": {
                        "title": {"runs": [{"text": "Slow Harbour"}]},
                        "navigationEndpoint": {
                          "browseEndpoint": {
                            "browseId": "MPREb_saved1",
                            "browseEndpointContextSupportedConfigs": {
                              "browseEndpointContextMusicConfig": {
                                "pageType": "MUSIC_PAGE_TYPE_ALBUM"
                              }
                            }
                          }
                        },
                        "subtitle": {"runs": [
                          {"text": "Album"}, {"text": " \u2022 "},
                          {"text": "Ines Valado"}, {"text": " \u2022 "}, {"text": "2020"}
                        ]},
                        "thumbnailRenderer": {"musicThumbnailRenderer": {"thumbnail": {"thumbnails": [
                          {"url": "https://img.example/saved-album.jpg"}
                        ]}}},
                        "menu": {"menuRenderer": {"items": [
                          {"menuNavigationItemRenderer": {"navigationEndpoint": {
                            "watchPlaylistEndpoint": {"playlistId": "OLAK5uy_saved1"}
                          }}}
                        ]}}
                      }
                    }
                  ],
                  "continuations": [{"nextContinuationData": {"continuation": "saved-album-next"}}]
                }
              }]
            }
          }
        }
      }]
    }
  }
})JSON";

constexpr char kLibraryArtistsResponse[] = R"JSON({
  "contents": {
    "singleColumnBrowseResultsRenderer": {
      "tabs": [{
        "tabRenderer": {
          "content": {
            "sectionListRenderer": {
              "contents": [{
                "musicShelfRenderer": {
                  "contents": [
                    {
                      "musicResponsiveListItemRenderer": {
                        "flexColumns": [
                          {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{"text": "Oda Lindberg"}]}}},
                          {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{"text": "5K subscribers"}]}}}
                        ],
                        "thumbnail": {"musicThumbnailRenderer": {"thumbnail": {"thumbnails": [
                          {"url": "https://img.example/saved-artist.jpg"}
                        ]}}},
                        "navigationEndpoint": {
                          "browseEndpoint": {
                            "browseId": "UCartist2",
                            "browseEndpointContextSupportedConfigs": {
                              "browseEndpointContextMusicConfig": {
                                "pageType": "MUSIC_PAGE_TYPE_ARTIST"
                              }
                            }
                          }
                        }
                      }
                    }
                  ],
                  "continuations": [{
                    "nextContinuationData": {"continuation": "saved-artist-next"}
                  }]
                }
              }]
            }
          }
        }
      }]
    }
  }
})JSON";

constexpr char kAlbumTracksResponse[] = R"JSON({
  "contents": {
    "twoColumnBrowseResultsRenderer": {
      "secondaryContents": {
        "sectionListRenderer": {
          "contents": [{
            "musicShelfRenderer": {
              "contents": [
                {
                  "musicResponsiveListItemRenderer": {
                    "playlistItemData": {"videoId": "alb1"},
                    "flexColumns": [
                      {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{"text": "Harbour Lights"}]}}},
                      {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{"text": "Ines Valado"}]}}},
                      {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{"text": "1M plays"}]}}}
                    ],
                    "fixedColumns": [
                      {"musicResponsiveListItemFixedColumnRenderer": {"text": {"runs": [{"text": "3:00"}]}}}
                    ]
                  }
                },
                {
                  "musicResponsiveListItemRenderer": {
                    "playlistItemData": {"videoId": "alb2"},
                    "flexColumns": [
                      {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{"text": "Quiet Pier"}]}}},
                      {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{"text": "Ines Valado"}]}}}
                    ],
                    "fixedColumns": [
                      {"musicResponsiveListItemFixedColumnRenderer": {"text": {"runs": [{"text": "4:05"}]}}}
                    ]
                  }
                }
              ]
            }
          }]
        }
      }
    }
  }
})JSON";

constexpr char kArtistTracksResponse[] = R"JSON({
  "contents": {
    "singleColumnBrowseResultsRenderer": {
      "tabs": [{
        "tabRenderer": {
          "content": {
            "sectionListRenderer": {
              "contents": [{
                "musicShelfRenderer": {
                  "contents": [
                    {
                      "musicResponsiveListItemRenderer": {
                        "playlistItemData": {"videoId": "art1"},
                        "flexColumns": [
                          {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{"text": "Mesmerizer"}]}}},
                          {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [
                            {"text": "Ines Valado"}, {"text": ", "}, {"text": "Oda Lindberg"}
                          ]}}},
                          {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{"text": "243M plays"}]}}},
                          {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [{
                            "text": "Slow Harbour",
                            "navigationEndpoint": {"browseEndpoint": {"browseId": "MPREb_record"}}
                          }]}}}
                        ]
                      }
                    }
                  ]
                }
              }]
            }
          }
        }
      }]
    }
  }
})JSON";

__unsafe std::string headerValue(const LocalHttpServer::Request& request, const char* name) {
    const auto found = request.headers.find(name);
    return found == request.headers.end() ? std::string() : found->second;
}

}

MOTE_TEST(http_client_url_policy) {
    MOTE_CHECK(HttpClient::isAllowedUrl("https://music.youtube.com/youtubei/v1/search", false));
    MOTE_CHECK(!HttpClient::isAllowedUrl("http://music.youtube.com/x", false));
    MOTE_CHECK(!HttpClient::isAllowedUrl("http://127.0.0.1:8080/x", false));
    MOTE_CHECK(HttpClient::isAllowedUrl("http://127.0.0.1:8080/x", true));
    MOTE_CHECK(HttpClient::isAllowedUrl("http://localhost:9/x", true));
    MOTE_CHECK(HttpClient::isAllowedUrl("http://[::1]:9/x", true));
    MOTE_CHECK(!HttpClient::isAllowedUrl("http://example.com/x", true));
    MOTE_CHECK(!HttpClient::isAllowedUrl("http://127.0.0.2/x", true));
    MOTE_CHECK(!HttpClient::isAllowedUrl("https://user:pass@example.com/x", false));
    MOTE_CHECK(!HttpClient::isAllowedUrl("https://example.com/a\r\nX: y", false));
    MOTE_CHECK(!HttpClient::isAllowedUrl("ftp://example.com/x", false));
}

MOTE_TEST(http_client_gets_posts_limits_and_rejects_loopback_without_flag) {
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target == "/json") {
            response.body = R"({"ok":true})";
        } else if (request.target == "/echo") {
            response.body = request.body;
        } else if (request.target == "/big") {
            response.body = std::string(1000, 'x');
        } else if (request.target == "/slow") {
            response.body = "late";
            response.delayMs = 400;
        } else {
            response.status = 404;
            response.body = "{\"error\":\"not found\"}";
        }
        return response;
    }));

    HttpClient client(true);
    HttpRequest basic;
    basic.url = server.baseUrl() + "/json";
    auto response = client.send(basic);
    MOTE_REQUIRE(response.has_value());
    MOTE_CHECK_EQ(response->status, 200L);
    MOTE_CHECK_EQ(response->body, std::string("{\"ok\":true}"));

    HttpRequest post;
    post.method = "POST";
    post.url = server.baseUrl() + "/echo";
    post.headers.push_back("Content-Type: text/plain");
    post.body = "hello body";
    auto posted = client.send(post);
    MOTE_REQUIRE(posted.has_value());
    MOTE_CHECK_EQ(posted->body, std::string("hello body"));

    HttpRequest limited;
    limited.url = server.baseUrl() + "/big";
    limited.maxResponseBytes = 64;
    auto rejected = client.send(limited);
    MOTE_CHECK(!rejected.has_value());

    HttpRequest slow;
    slow.url = server.baseUrl() + "/slow";
    slow.timeoutMs = 80;
    auto timedOut = client.send(slow);
    MOTE_CHECK(!timedOut.has_value());

    HttpRequest badHeader;
    badHeader.url = server.baseUrl() + "/json";
    badHeader.headers.push_back("Bad: value\r\nInjected: yes");
    auto badHeaderResult = client.send(badHeader);
    MOTE_CHECK(!badHeaderResult.has_value());

    HttpClient strict(false);
    auto strictResult = strict.send(basic);
    MOTE_CHECK(!strictResult.has_value());
    MOTE_CHECK_EQ(server.requests().size(), size_t(4));
    const auto requests = server.requests();
    MOTE_CHECK_EQ(requests[0].method, std::string("GET"));
    MOTE_CHECK_EQ(requests[1].method, std::string("POST"));
    MOTE_CHECK_EQ(requests[1].body, std::string("hello body"));
    MOTE_CHECK_EQ(headerValue(requests[1], "content-type"), std::string("text/plain"));
    MOTE_CHECK_EQ(headerValue(requests[1], "user-agent"), std::string("mote/" MOTE_VERSION));

    server.stop();
}

MOTE_TEST(ytmusic_client_search_library_and_account) {
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/search", 0) == 0) {
            response.body = kSearchResponse;
        } else if (request.target.rfind("/youtubei/v1/browse", 0) == 0) {
            if (request.body.find("FEmusic_liked_playlists") != std::string::npos) {
                response.body = kPlaylistsResponse;
            } else if (request.body.find("FEmusic_liked_videos") != std::string::npos) {
                response.body = kSearchResponse;
            } else if (request.body.find("VLPL123") != std::string::npos) {
                response.body = kSearchResponse;
            } else {
                response.status = 400;
            }
        } else if (request.target.rfind("/youtubei/v1/account/account_menu", 0) == 0) {
            response.body =
                R"({"contents":{"accountSettings":{"accountName":"Test Listener","accountId":"acct-123"}}})";
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    config.apiKey = "test-key";
    config.clientVersion = "1.20260101.00.00";
    YouTubeMusicClient client(http, config, "secret-token");

    auto search = client.search("lanterns", RemoteSearchFilter::Songs);
    MOTE_REQUIRE(search.has_value());
    MOTE_REQUIRE(search->tracks.size() == 2);
    MOTE_CHECK_EQ(search->tracks[0].id, std::string("vid1"));
    MOTE_CHECK_EQ(search->tracks[0].title, std::string("Lanterns Out"));
    MOTE_CHECK_EQ(search->tracks[0].artist, std::string("Ines Valado"));
    MOTE_CHECK_EQ(search->tracks[0].album, std::string("Slow Harbour"));
    MOTE_CHECK_EQ(search->tracks[0].durationMs, int64_t(248000));
    MOTE_CHECK_EQ(search->tracks[0].thumbnailUrl, std::string("https://img.example/large.jpg"));
    MOTE_CHECK_EQ(search->tracks[1].title, std::string("Paper Moons"));
    MOTE_CHECK_EQ(search->tracks[1].artist, std::string("Oda Lindberg"));
    MOTE_CHECK_EQ(search->tracks[1].durationMs, int64_t(201000));
    MOTE_CHECK_EQ(search->continuation, std::string("next-token"));

    auto liked = client.likedTracks();
    MOTE_REQUIRE(liked.has_value());
    MOTE_CHECK_EQ(liked->tracks.size(), size_t(2));
    MOTE_CHECK_EQ(liked->continuation, std::string("next-token"));

    auto lists = client.playlists();
    MOTE_REQUIRE(lists.has_value());
    MOTE_REQUIRE(lists->playlists.size() == 2);
    MOTE_CHECK_EQ(lists->playlists[0].id, std::string("PL123"));
    MOTE_CHECK_EQ(lists->playlists[0].title, std::string("Late drive"));
    MOTE_CHECK_EQ(lists->playlists[0].description, std::string("12 songs"));
    MOTE_CHECK_EQ(lists->playlists[1].id, std::string("PL456"));

    auto playlistTracks = client.playlistTracks("PL123");
    MOTE_REQUIRE(playlistTracks.has_value());
    MOTE_CHECK_EQ(playlistTracks->tracks.size(), size_t(2));

    auto account = client.account();
    MOTE_REQUIRE(account.has_value());
    MOTE_CHECK_EQ(account->id, std::string("acct-123"));
    MOTE_CHECK_EQ(account->name, std::string("Test Listener"));

    const auto requests = server.requests();
    MOTE_REQUIRE(!requests.empty());
    for (const auto& request : requests) {
        MOTE_CHECK_EQ(headerValue(request, "authorization"), std::string("Bearer secret-token"));
        MOTE_CHECK_EQ(headerValue(request, "content-type"), std::string("application/json"));
        MOTE_CHECK_EQ(headerValue(request, "x-goog-api-key"), std::string("test-key"));
        MOTE_CHECK(request.target.find("prettyPrint=false") != std::string::npos);
        MOTE_CHECK(request.target.find("key=test-key") != std::string::npos);
        MOTE_CHECK(request.body.find("\"clientName\":\"WEB_REMIX\"") != std::string::npos);
        MOTE_CHECK(
            request.body.find("\"clientVersion\":\"1.20260101.00.00\"") != std::string::npos
        );
    }
    MOTE_CHECK(requests[0].target.rfind("/youtubei/v1/search", 0) == 0);
    MOTE_CHECK(requests[0].body.find("\"query\":\"lanterns\"") != std::string::npos);
    MOTE_CHECK(
        requests[2].body.find("\"browseId\":\"FEmusic_liked_playlists\"") != std::string::npos
    );
    MOTE_CHECK(requests[3].body.find("\"browseId\":\"VLPL123\"") != std::string::npos);

    server.stop();
}

MOTE_TEST(ytmusic_client_watch_radio_and_lyrics) {
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/next", 0) == 0) {
            response.body = request.body.find("\"videoId\":\"no-lyrics\"") != std::string::npos
                ? R"({"contents":{}})"
                : kWatchPlaylistResponse;
        } else if (request.target.rfind("/youtubei/v1/browse", 0) == 0) {
            if (request.body.find("\"browseId\":\"MPLYt_lyrics_1\"") != std::string::npos) {
                response.body = kLyricsResponse;
            } else {
                response.status = 400;
            }
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    YouTubeMusicClient client(http, config, "secret-token");

    auto radio = client.watchPlaylist("vid1", true);
    MOTE_REQUIRE(radio.has_value());
    MOTE_REQUIRE(radio->tracks.size() == 2);
    MOTE_CHECK_EQ(radio->tracks[0].id, std::string("vid1"));
    MOTE_CHECK_EQ(radio->tracks[0].title, std::string("Lanterns Out"));
    MOTE_CHECK_EQ(radio->tracks[0].artist, std::string("Ines Valado"));
    MOTE_CHECK_EQ(radio->tracks[0].album, std::string("Slow Harbour"));
    MOTE_CHECK_EQ(radio->tracks[0].durationMs, int64_t(248000));
    MOTE_CHECK_EQ(
        radio->tracks[0].thumbnailUrl,
        std::string("https://img.example/watch-large.jpg")
    );
    MOTE_CHECK_EQ(radio->tracks[1].id, std::string("vid2"));
    MOTE_CHECK_EQ(radio->tracks[1].title, std::string("Paper Moons"));
    MOTE_CHECK_EQ(radio->tracks[1].artist, std::string("Oda Lindberg"));
    MOTE_CHECK_EQ(radio->tracks[1].durationMs, int64_t(201000));
    MOTE_CHECK_EQ(radio->lyricsBrowseId, std::string("MPLYt_lyrics_1"));

    auto lyrics = client.lyricsForVideo("vid1");
    MOTE_REQUIRE(lyrics.has_value());
    MOTE_CHECK_EQ(*lyrics, std::string("First line\nSecond line\nThird line"));
    MOTE_CHECK(!client.lyricsForVideo("no-lyrics").has_value());

    const auto requests = server.requests();
    MOTE_REQUIRE(requests.size() == 4);
    MOTE_CHECK(requests[0].target.rfind("/youtubei/v1/next", 0) == 0);
    MOTE_CHECK(requests[0].body.find("\"videoId\":\"vid1\"") != std::string::npos);
    MOTE_CHECK(requests[0].body.find("\"playlistId\":\"RDAMVMvid1\"") != std::string::npos);
    MOTE_CHECK(requests[0].body.find("\"params\":\"wAEB\"") != std::string::npos);
    MOTE_CHECK(
        requests[1].body.find("\"watchEndpointMusicSupportedConfigs\"") != std::string::npos
    );
    MOTE_CHECK(requests[1].body.find("\"params\"") == std::string::npos);
    MOTE_CHECK(requests[2].target.rfind("/youtubei/v1/browse", 0) == 0);
    MOTE_CHECK(requests[2].body.find("\"browseId\":\"MPLYt_lyrics_1\"") != std::string::npos);
    for (const auto& request : requests) {
        MOTE_CHECK_EQ(headerValue(request, "authorization"), std::string("Bearer secret-token"));
    }

    server.stop();
}

MOTE_TEST(ytmusic_client_catalog_filters_library_and_detail) {
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/search", 0) == 0) {
            if (request.body.find("EgWKAQIYAWoMEA4QChADEAQQCRAF") != std::string::npos) {
                response.body = kAlbumSearchResponse;
            } else if (request.body.find("EgWKAQIgAWoMEA4QChADEAQQCRAF") != std::string::npos) {
                response.body = kArtistSearchResponse;
            } else if (request.body.find("EgWKAQIoAWoMEA4QChADEAQQCRAF") != std::string::npos) {
                response.body = kPlaylistSearchResponse;
            } else {
                response.body = kSearchResponse;
            }
        } else if (request.target.rfind("/youtubei/v1/browse", 0) == 0) {
            if (request.body.find("FEmusic_liked_albums") != std::string::npos) {
                response.body = kLibraryAlbumsResponse;
            } else if (request.body.find("FEmusic_library_corpus_artists") != std::string::npos) {
                response.body = kLibraryArtistsResponse;
            } else if (request.body.find("MPREb_album1") != std::string::npos) {
                response.body = kAlbumTracksResponse;
            } else if (request.body.find("UCartist1") != std::string::npos) {
                response.body = kArtistTracksResponse;
            } else if (request.body.find("VLPL778") != std::string::npos) {
                response.body = kSearchResponse;
            } else {
                response.status = 400;
            }
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    YouTubeMusicClient client(http, config, "secret-token");

    auto albumSearch = client.search("slow", RemoteSearchFilter::Albums);
    MOTE_REQUIRE(albumSearch.has_value());
    MOTE_REQUIRE(albumSearch->albums.size() == 1);
    const auto& album = albumSearch->albums[0];
    MOTE_CHECK_EQ(album.browseId, std::string("MPREb_album1"));
    MOTE_CHECK_EQ(album.playlistId, std::string("OLAK5uy_album1"));
    MOTE_CHECK_EQ(album.title, std::string("Slow Harbour"));
    MOTE_CHECK_EQ(album.artist, std::string("Ines Valado"));
    MOTE_CHECK_EQ(album.year, std::string("2019"));
    MOTE_CHECK_EQ(album.thumbnailUrl, std::string("https://img.example/album-large.jpg"));
    MOTE_CHECK_EQ(albumSearch->continuation, std::string("album-next"));

    auto albumMore = client.search("slow", RemoteSearchFilter::Albums, "album-next");
    MOTE_REQUIRE(albumMore.has_value());
    MOTE_CHECK_EQ(albumMore->albums.size(), size_t(1));
    const auto albumMoreRequest = server.requests().back();
    MOTE_CHECK(albumMoreRequest.target.find("ctoken=album-next") != std::string::npos);
    MOTE_CHECK(albumMoreRequest.target.find("continuation=album-next") != std::string::npos);

    auto artistSearch = client.search("ines", RemoteSearchFilter::Artists);
    MOTE_REQUIRE(artistSearch.has_value());
    MOTE_REQUIRE(artistSearch->artists.size() == 1);
    MOTE_CHECK_EQ(artistSearch->artists[0].browseId, std::string("UCartist1"));
    MOTE_CHECK_EQ(artistSearch->artists[0].name, std::string("Ines Valado"));
    MOTE_CHECK_EQ(artistSearch->artists[0].subtitle, std::string("12.3K subscribers"));
    MOTE_CHECK_EQ(
        artistSearch->artists[0].thumbnailUrl,
        std::string("https://img.example/artist.jpg")
    );
    MOTE_CHECK_EQ(artistSearch->continuation, std::string("artist-next"));

    auto playlistSearch = client.search("road", RemoteSearchFilter::Playlists);
    MOTE_REQUIRE(playlistSearch.has_value());
    MOTE_REQUIRE(playlistSearch->playlists.size() == 1);
    MOTE_CHECK_EQ(playlistSearch->playlists[0].id, std::string("PL778"));
    MOTE_CHECK_EQ(playlistSearch->playlists[0].title, std::string("Road trip"));
    MOTE_CHECK_EQ(playlistSearch->playlists[0].description, std::string("Playlist • 25 songs"));
    MOTE_CHECK_EQ(
        playlistSearch->playlists[0].thumbnailUrl,
        std::string("https://img.example/playlist.jpg")
    );
    MOTE_CHECK_EQ(playlistSearch->continuation, std::string("playlist-next"));

    auto savedAlbums = client.libraryAlbums();
    MOTE_REQUIRE(savedAlbums.has_value());
    MOTE_REQUIRE(savedAlbums->albums.size() == 1);
    MOTE_CHECK_EQ(savedAlbums->albums[0].browseId, std::string("MPREb_saved1"));
    MOTE_CHECK_EQ(savedAlbums->albums[0].playlistId, std::string("OLAK5uy_saved1"));
    MOTE_CHECK_EQ(savedAlbums->albums[0].title, std::string("Slow Harbour"));
    MOTE_CHECK_EQ(savedAlbums->albums[0].artist, std::string("Ines Valado"));
    MOTE_CHECK_EQ(savedAlbums->albums[0].year, std::string("2020"));
    MOTE_CHECK_EQ(
        savedAlbums->albums[0].thumbnailUrl,
        std::string("https://img.example/saved-album.jpg")
    );
    MOTE_CHECK_EQ(savedAlbums->continuation, std::string("saved-album-next"));
    auto savedAlbumMore = client.libraryAlbums("saved-album-next");
    MOTE_REQUIRE(savedAlbumMore.has_value());
    MOTE_CHECK(
        server.requests().back().target.find("ctoken=saved-album-next") != std::string::npos
    );

    auto savedArtists = client.libraryArtists();
    MOTE_REQUIRE(savedArtists.has_value());
    MOTE_REQUIRE(savedArtists->artists.size() == 1);
    MOTE_CHECK_EQ(savedArtists->artists[0].browseId, std::string("UCartist2"));
    MOTE_CHECK_EQ(savedArtists->artists[0].name, std::string("Oda Lindberg"));
    MOTE_CHECK_EQ(savedArtists->artists[0].subtitle, std::string("5K subscribers"));
    MOTE_CHECK_EQ(savedArtists->continuation, std::string("saved-artist-next"));

    auto albumTracks = client.albumTracks("MPREb_album1");
    MOTE_REQUIRE(albumTracks.has_value());
    MOTE_REQUIRE(albumTracks->tracks.size() == 2);
    MOTE_CHECK_EQ(albumTracks->tracks[0].id, std::string("alb1"));
    MOTE_CHECK_EQ(albumTracks->tracks[0].title, std::string("Harbour Lights"));
    MOTE_CHECK_EQ(albumTracks->tracks[0].artist, std::string("Ines Valado"));
    MOTE_CHECK_EQ(albumTracks->tracks[0].durationMs, int64_t(180000));
    MOTE_CHECK_EQ(albumTracks->tracks[1].title, std::string("Quiet Pier"));
    MOTE_CHECK_EQ(albumTracks->tracks[1].durationMs, int64_t(245000));

    auto artistTracks = client.artistTracks("UCartist1");
    MOTE_REQUIRE(artistTracks.has_value());
    MOTE_REQUIRE(artistTracks->tracks.size() == 1);
    MOTE_CHECK_EQ(artistTracks->tracks[0].id, std::string("art1"));
    MOTE_CHECK_EQ(artistTracks->tracks[0].title, std::string("Mesmerizer"));
    MOTE_CHECK_EQ(artistTracks->tracks[0].artist, std::string("Ines Valado, Oda Lindberg"));
    MOTE_CHECK_EQ(artistTracks->tracks[0].album, std::string("Slow Harbour"));

    auto playlistPage = client.playlistTracks("PL778", "play-next");
    MOTE_REQUIRE(playlistPage.has_value());
    MOTE_CHECK_EQ(playlistPage->tracks.size(), size_t(2));
    MOTE_CHECK(server.requests().back().target.find("ctoken=play-next") != std::string::npos);
    const auto requestCount = server.requests().size();
    MOTE_CHECK(!client.search("slow", RemoteSearchFilter::Albums, "bad token").has_value());
    MOTE_CHECK_EQ(server.requests().size(), requestCount);

    server.stop();
}

MOTE_TEST(ytmusic_client_resolves_plain_audio_stream) {
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/visitor_id", 0) == 0) {
            response.body = R"({"responseContext":{"visitorData":"visitor-token-123"}})";
        } else if (request.target.rfind("/youtubei/v1/player", 0) == 0) {
            if (request.body.find("blocked-video") != std::string::npos) {
                response.body =
                    R"({"playabilityStatus":{"status":"LOGIN_REQUIRED","reason":"Sign in to confirm"}})";
            } else {
                response.body =
                    R"({"playabilityStatus":{"status":"OK"},"videoDetails":{"lengthSeconds":"123"},"streamingData":{"adaptiveFormats":[)"
                    R"({"itag":140,"mimeType":"audio/mp4; codecs=\"mp4a.40.2\"","bitrate":130000,"contentLength":"2000000","url":"https://audio.example/aac"})"
                    R"(,{"itag":250,"mimeType":"audio/webm; codecs=\"opus\"","averageBitrate":67000,"contentLength":"3000000","url":"https://audio.example/opus250"})"
                    R"(,{"itag":251,"mimeType":"audio/webm; codecs=\"opus\"","averageBitrate":133000,"contentLength":"6000000","url":"https://audio.example/opus251"})"
                    R"(,{"itag":774,"mimeType":"audio/webm; codecs=\"opus\"","averageBitrate":250000,"contentLength":"9000000","url":"https://audio.example/opus774"})"
                    R"(,{"itag":252,"mimeType":"audio/webm; codecs=\"opus\"","averageBitrate":12000,"contentLength":"500000","signatureCipher":"s=abc"})"
                    R"(]}})";
            }
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = "https://music.youtube.com";
    config.streamBaseUrl = server.baseUrl();
    YouTubeMusicClient client(http, config, "secret-token");

    auto visitor = client.visitorId();
    MOTE_REQUIRE(visitor.has_value());
    MOTE_CHECK_EQ(*visitor, std::string("visitor-token-123"));

    auto stream = client.resolveAudioStream("vid1", *visitor);
    MOTE_REQUIRE(stream.has_value());
    MOTE_CHECK_EQ(stream->url, std::string("https://audio.example/opus251"));
    MOTE_CHECK_EQ(stream->mimeType, std::string("audio/webm; codecs=\"opus\""));
    MOTE_CHECK_EQ(stream->itag, 251);
    MOTE_CHECK_EQ(stream->contentLength, int64_t(6000000));
    MOTE_CHECK_EQ(stream->durationMs, int64_t(123000));
    MOTE_CHECK(!stream->userAgent.empty());

    auto blocked = client.resolveAudioStream("blocked-video", *visitor);
    MOTE_CHECK(!blocked.has_value());
    MOTE_CHECK(blocked.error().message.find("LOGIN_REQUIRED") != std::string::npos);

    const auto requests = server.requests();
    MOTE_REQUIRE(requests.size() == 3);
    MOTE_CHECK(requests[0].target.rfind("/youtubei/v1/visitor_id", 0) == 0);
    MOTE_CHECK(requests[0].headers.count("authorization") == 0);
    MOTE_CHECK(requests[0].body.find("\"clientName\":\"VISIONOS\"") != std::string::npos);
    MOTE_CHECK(requests[1].body.find("\"visitorData\":\"visitor-token-123\"") != std::string::npos);
    MOTE_CHECK_EQ(headerValue(requests[1], "x-goog-visitor-id"), std::string("visitor-token-123"));
    MOTE_CHECK_EQ(headerValue(requests[1], "x-youtube-client-name"), std::string("101"));
    MOTE_CHECK(requests[1].body.find("\"videoId\":\"vid1\"") != std::string::npos);
    MOTE_CHECK(requests[1].headers.count("authorization") == 0);

    server.stop();
}

MOTE_TEST(remote_stream_decodes_webm_opus_with_range_seek) {
    std::ifstream fixture(std::string(MOTE_FIXTURE_DIR) + "/tone.webm", std::ios::binary);
    MOTE_REQUIRE(fixture.good());
    const std::string audio(
        (std::istreambuf_iterator<char>(fixture)),
        std::istreambuf_iterator<char>()
    );
    MOTE_REQUIRE(audio.size() > 1000);

    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&audio](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target != "/tone.webm") {
            response.status = 404;
            return response;
        }
        const auto range = request.headers.find("range");
        if (range == request.headers.end() || range->second.rfind("bytes=", 0) != 0) {
            response.status = 400;
            return response;
        }
        const auto value = range->second.substr(6);
        const auto dash = value.find('-');
        if (dash == std::string::npos) {
            response.status = 400;
            return response;
        }
        const auto start = std::strtoull(value.substr(0, dash).c_str(), nullptr, 10);
        const auto end = std::strtoull(value.substr(dash + 1).c_str(), nullptr, 10);
        if (start >= audio.size() || end < start) {
            response.status = 416;
            return response;
        }
        const auto last = std::min<size_t>(audio.size() - 1, static_cast<size_t>(end));
        response.status = 206;
        response.contentType = "audio/webm";
        response.headers.push_back(
            "Content-Range: bytes " + std::to_string(start) + "-" + std::to_string(last) + "/" +
            std::to_string(audio.size())
        );
        response.body = audio.substr(static_cast<size_t>(start), last - start + 1);
        return response;
    }));

    Decoder decoder;
    RemoteAudioSpec spec;
    spec.url = server.baseUrl() + "/tone.webm";
    spec.userAgent = "mote-test-stream";
    spec.contentLength = static_cast<int64_t>(audio.size());
    spec.durationMs = 2000;
    spec.allowInsecureLoopback = true;
    MOTE_REQUIRE(decoder.openRemote(spec).has_value());
    MOTE_CHECK(decoder.format().opus);
    MOTE_CHECK(decoder.format().sourceSampleRate == 48000);
    MOTE_CHECK(decoder.format().sourceChannels == 2);
    MOTE_CHECK(decoder.format().durationMs >= 1500);

    std::vector<int16_t> pcm(4096 * 2);
    int64_t totalFrames = 0;
    int64_t peak = 0;
    for (int chunk = 0; chunk < 80; ++chunk) {
        auto decoded = decoder.decode(pcm);
        MOTE_REQUIRE(decoded.has_value());
        if (*decoded == 0) {
            break;
        }
        totalFrames += static_cast<int64_t>(*decoded);
        for (uint32_t index = 0; index < *decoded * 2; ++index) {
            peak = std::max<int64_t>(peak, std::abs(static_cast<int>(pcm[index])));
        }
    }
    MOTE_CHECK(totalFrames > 80000);
    MOTE_CHECK(peak > 1000);

    MOTE_REQUIRE(decoder.seekMs(1000).has_value());
    auto afterSeek = decoder.decode(std::span<int16_t>(pcm).first(2048 * 2));
    MOTE_REQUIRE(afterSeek.has_value());
    MOTE_CHECK(*afterSeek > 0);
    MOTE_CHECK(decoder.positionMs() >= 1000);

    decoder.close();
    const auto requests = server.requests();
    MOTE_CHECK(requests.size() >= 2);
    for (const auto& request : requests) {
        MOTE_CHECK_EQ(headerValue(request, "user-agent"), std::string("mote-test-stream"));
        MOTE_CHECK(request.headers.count("range") == 1);
    }
    server.stop();
}

MOTE_TEST(ytmusic_parses_split_artist_rows_and_nested_thumbnail) {
    constexpr char kSongResponse[] = R"JSON({
      "contents": {
        "musicShelfRenderer": {
          "contents": [{
            "musicResponsiveListItemRenderer": {
              "playlistItemData": {"videoId": "vid-split"},
              "flexColumns": [
                {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [
                  {"text": "Get Lucky"}
                ]}}},
                {"musicResponsiveListItemFlexColumnRenderer": {"text": {"runs": [
                  {"text": "Daft Punk"}, {"text": ", "}, {"text": "Pharrell Williams"},
                  {"text": " & "}, {"text": "Nile Rodgers"}, {"text": " \u2022 "},
                  {"text": "Random Access Memories"}, {"text": " \u2022 "}, {"text": "6:10"}
                ]}}}
              ],
              "thumbnail": {"musicThumbnailRenderer": {"thumbnail": {"thumbnails": [
                {"url": "https://img.example/small.jpg", "width": 60, "height": 60},
                {"url": "https://img.example/large.jpg", "width": 120, "height": 120}
              ]}}}
            }
          }]
        }
      }
    })JSON";
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&kSongResponse](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/search", 0) == 0) {
            response.body = kSongResponse;
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    config.streamBaseUrl = server.baseUrl();
    YouTubeMusicClient client(http, config, "token");
    auto search = client.search("get lucky", RemoteSearchFilter::Songs);
    MOTE_REQUIRE(search.has_value());
    MOTE_REQUIRE(search->tracks.size() == 1);
    MOTE_CHECK_EQ(
        search->tracks[0].artist,
        std::string("Daft Punk, Pharrell Williams & Nile Rodgers")
    );
    MOTE_CHECK_EQ(search->tracks[0].album, std::string("Random Access Memories"));
    MOTE_CHECK_EQ(search->tracks[0].durationMs, int64_t(370000));
    MOTE_CHECK_EQ(search->tracks[0].thumbnailUrl, std::string("https://img.example/large.jpg"));

    const auto requests = server.requests();
    MOTE_REQUIRE(requests.size() == 1);
    MOTE_CHECK(requests[0].body.find("EgWKAQIIAWoMEA4QChADEAQQCRAF") != std::string::npos);
    server.stop();
}

MOTE_TEST(remote_stream_pause_resume_repeatedly) {
    std::ifstream fixture(std::string(MOTE_FIXTURE_DIR) + "/tone.webm", std::ios::binary);
    MOTE_REQUIRE(fixture.good());
    const std::string audio(
        (std::istreambuf_iterator<char>(fixture)),
        std::istreambuf_iterator<char>()
    );
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&audio](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target != "/tone.webm") {
            response.status = 404;
            return response;
        }
        const auto range = request.headers.find("range");
        if (range == request.headers.end() || range->second.rfind("bytes=", 0) != 0) {
            response.status = 400;
            return response;
        }
        const auto value = range->second.substr(6);
        const auto dash = value.find('-');
        if (dash == std::string::npos) {
            response.status = 400;
            return response;
        }
        const auto start = std::strtoull(value.substr(0, dash).c_str(), nullptr, 10);
        const auto end = std::strtoull(value.substr(dash + 1).c_str(), nullptr, 10);
        if (start >= audio.size() || end < start) {
            response.status = 416;
            return response;
        }
        const auto last = std::min<size_t>(audio.size() - 1, static_cast<size_t>(end));
        response.status = 206;
        response.contentType = "audio/webm";
        response.headers.push_back(
            "Content-Range: bytes " + std::to_string(start) + "-" + std::to_string(last) + "/" +
            std::to_string(audio.size())
        );
        response.body = audio.substr(static_cast<size_t>(start), last - start + 1);
        return response;
    }));

    PlaybackEngine engine(EngineOptions{true, 12000, 20});
    RemoteAudioSpec spec;
    spec.url = server.baseUrl() + "/tone.webm";
    spec.userAgent = "mote-test-stream";
    spec.contentLength = static_cast<int64_t>(audio.size());
    spec.durationMs = 2000;
    spec.allowInsecureLoopback = true;
    engine.playRemote(spec, 0);
    const auto waitFor = [&engine](PlaybackState expected, int64_t timeoutMs) {
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline) {
            while (auto event = engine.pollEvent()) {
                MOTE_CHECK(event->kind != EngineEventKind::Error);
                MOTE_CHECK(event->kind != EngineEventKind::TrackFinished);
            }
            if (engine.state() == expected) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    };
    MOTE_REQUIRE(waitFor(PlaybackState::Playing, 3000));
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    const auto positionBeforePause = engine.positionMs();
    MOTE_CHECK(positionBeforePause > 0);
    engine.pause();
    MOTE_REQUIRE(waitFor(PlaybackState::Paused, 1000));
    engine.resume();
    MOTE_REQUIRE(waitFor(PlaybackState::Playing, 3000));
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    MOTE_CHECK(engine.positionMs() >= positionBeforePause);
    engine.pause();
    MOTE_REQUIRE(waitFor(PlaybackState::Paused, 1000));
    engine.resume();
    MOTE_REQUIRE(waitFor(PlaybackState::Playing, 3000));
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    MOTE_CHECK(engine.state() == PlaybackState::Playing);
    while (auto event = engine.pollEvent()) {
        MOTE_CHECK(event->kind != EngineEventKind::Error);
        MOTE_CHECK(event->kind != EngineEventKind::TrackFinished);
    }
    engine.shutdown();
    server.stop();
}

MOTE_TEST(remote_downloader_writes_organized_tagged_opus) {
    std::ifstream toneFixture(std::string(MOTE_FIXTURE_DIR) + "/tone.webm", std::ios::binary);
    MOTE_REQUIRE(toneFixture.good());
    const std::string audio(
        (std::istreambuf_iterator<char>(toneFixture)),
        std::istreambuf_iterator<char>()
    );
    std::ifstream coverFixture(std::string(MOTE_FIXTURE_DIR) + "/cover.png", std::ios::binary);
    MOTE_REQUIRE(coverFixture.good());
    const std::string cover(
        (std::istreambuf_iterator<char>(coverFixture)),
        std::istreambuf_iterator<char>()
    );

    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&server, &audio, &cover](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/visitor_id", 0) == 0) {
            response.body = R"({"responseContext":{"visitorData":"visitor-download"}})";
        } else if (request.target.rfind("/youtubei/v1/player", 0) == 0) {
            if (request.body.find("\"visitorData\":\"visitor-download\"") == std::string::npos) {
                response.status = 400;
                return response;
            }
            response.body =
                std::string(
                    R"({"playabilityStatus":{"status":"OK"},"streamingData":{"adaptiveFormats":[{"itag":251,"mimeType":"audio/webm; codecs=\"opus\"","averageBitrate":132000,"contentLength":")"
                ) +
                std::to_string(audio.size()) + R"(","approxDurationMs":"2000","url":")" +
                server.baseUrl() + R"(/tone.webm"}]}})";
        } else if (request.target == "/tone.webm") {
            const auto range = request.headers.find("range");
            if (range == request.headers.end() || range->second.rfind("bytes=", 0) != 0) {
                response.status = 400;
                return response;
            }
            const auto value = range->second.substr(6);
            const auto dash = value.find('-');
            if (dash == std::string::npos) {
                response.status = 400;
                return response;
            }
            const auto start = std::strtoull(value.substr(0, dash).c_str(), nullptr, 10);
            const auto end = std::strtoull(value.substr(dash + 1).c_str(), nullptr, 10);
            if (start >= audio.size() || end < start) {
                response.status = 416;
                return response;
            }
            const auto last = std::min<size_t>(audio.size() - 1, static_cast<size_t>(end));
            response.status = 206;
            response.contentType = "audio/webm";
            response.headers.push_back(
                "Content-Range: bytes " + std::to_string(start) + "-" + std::to_string(last) + "/" +
                std::to_string(audio.size())
            );
            response.body = audio.substr(static_cast<size_t>(start), last - start + 1);
        } else if (request.target == "/cover.png") {
            response.contentType = "image/png";
            response.body = cover;
        } else {
            response.status = 404;
        }
        return response;
    }));

    const auto rootPath = std::filesystem::temp_directory_path() / "mote-download-test";
    std::error_code error;
    std::filesystem::remove_all(rootPath, error);
    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    config.streamBaseUrl = server.baseUrl();
    RemoteDownloader downloader(config, true);

    RemoteTrack track;
    track.id = "vid1";
    track.title = "Test Song";
    track.artist = "Test Artist";
    track.album = "Test Album";
    track.thumbnailUrl = server.baseUrl() + "/cover.png";
    auto downloaded = downloader.download(track, rootPath.string());
    MOTE_REQUIRE(downloaded.has_value());
    const auto expected = rootPath / "Test Artist" / "Test Album" / "Test Song.opus";
    MOTE_CHECK_EQ(downloaded->path, expected.string());
    MOTE_CHECK(std::filesystem::is_regular_file(expected));
    MOTE_CHECK(!std::filesystem::exists(expected.string() + ".part"));

    auto metadata = readMetadata(downloaded->path);
    MOTE_REQUIRE(metadata.has_value());
    MOTE_CHECK_EQ(metadata->format, std::string("opus"));
    MOTE_CHECK_EQ(metadata->title, std::string("Test Song"));
    MOTE_CHECK_EQ(metadata->artist, std::string("Test Artist"));
    MOTE_CHECK_EQ(metadata->album, std::string("Test Album"));
    MOTE_CHECK_EQ(metadata->sourceId, std::string("vid1"));
    MOTE_CHECK(metadata->durationMs >= 1900);
    MOTE_CHECK_EQ(metadata->artwork.mime, std::string("image/png"));
    MOTE_CHECK(!metadata->artwork.bytes.empty());

    Decoder decoder;
    MOTE_REQUIRE(decoder.openFile(downloaded->path).has_value());
    std::vector<int16_t> pcm(1024 * 2);
    auto decoded = decoder.decode(pcm);
    MOTE_REQUIRE(decoded.has_value());
    MOTE_CHECK(*decoded > 0);
    decoder.close();

    RemoteTrack collision = track;
    collision.id = "vid2";
    auto second = downloader.download(collision, rootPath.string());
    MOTE_REQUIRE(second.has_value());
    MOTE_CHECK_EQ(
        second->path,
        (rootPath / "Test Artist" / "Test Album" / "Test Song [vid2].opus").string()
    );

    server.stop();
    std::filesystem::remove_all(rootPath, error);
}

MOTE_TEST(http_byte_source_preserves_bytes_across_buffer_boundary) {
    constexpr size_t kSize = 700 * 1024;
    std::string content(kSize, '\0');
    for (size_t index = 0; index < kSize; ++index) {
        content[index] = static_cast<char>((index * 31 + 7) & 0xFF);
    }
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&content](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target != "/stream") {
            response.status = 404;
            return response;
        }
        const auto range = request.headers.find("range");
        if (range == request.headers.end() || range->second.rfind("bytes=", 0) != 0) {
            response.status = 400;
            return response;
        }
        const auto value = range->second.substr(6);
        const auto dash = value.find('-');
        if (dash == std::string::npos) {
            response.status = 400;
            return response;
        }
        const auto start = std::strtoull(value.substr(0, dash).c_str(), nullptr, 10);
        const auto end = std::strtoull(value.substr(dash + 1).c_str(), nullptr, 10);
        if (start >= content.size() || end < start) {
            response.status = 416;
            return response;
        }
        const auto last = std::min<size_t>(content.size() - 1, static_cast<size_t>(end));
        response.status = 206;
        response.body = content.substr(static_cast<size_t>(start), last - start + 1);
        return response;
    }));

    HttpByteSourceOptions options;
    options.url = server.baseUrl() + "/stream";
    options.contentLength = static_cast<int64_t>(content.size());
    options.allowInsecureLoopback = true;
    HttpByteSource source(options);
    std::array<uint8_t, 4096> buffer{};
    size_t offset = 0;
    while (offset < content.size()) {
        auto read = source.read(buffer);
        MOTE_REQUIRE(read.has_value());
        MOTE_REQUIRE(*read > 0);
        MOTE_CHECK(std::memcmp(buffer.data(), content.data() + offset, *read) == 0);
        offset += *read;
    }
    auto eof = source.read(buffer);
    MOTE_REQUIRE(eof.has_value());
    MOTE_CHECK_EQ(*eof, size_t(0));
    server.stop();
}

MOTE_TEST(ytmusic_client_library_and_subscription_mutations) {
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/", 0) == 0) {
            response.body = "{}";
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    YouTubeMusicClient client(http, config, "token");

    MOTE_REQUIRE(client.setPlaylistSaved("OLAK5uy_saved", true).has_value());
    MOTE_REQUIRE(client.setPlaylistSaved("OLAK5uy_saved", false).has_value());
    MOTE_REQUIRE(client.setArtistSubscribed("UCartist", true).has_value());
    MOTE_REQUIRE(client.setArtistSubscribed("UCartist", false).has_value());
    MOTE_CHECK(!client.setPlaylistSaved("", true).has_value());
    MOTE_CHECK(!client.setArtistSubscribed("", true).has_value());

    const auto requests = server.requests();
    MOTE_REQUIRE(requests.size() == 4);
    MOTE_CHECK(requests[0].target.rfind("/youtubei/v1/like/like", 0) == 0);
    MOTE_CHECK(
        requests[0].body.find("\"target\":{\"playlistId\":\"OLAK5uy_saved\"}") != std::string::npos
    );
    MOTE_CHECK(requests[1].target.rfind("/youtubei/v1/like/removelike", 0) == 0);
    MOTE_CHECK(
        requests[1].body.find("\"target\":{\"playlistId\":\"OLAK5uy_saved\"}") != std::string::npos
    );
    MOTE_CHECK(requests[2].target.rfind("/youtubei/v1/subscription/subscribe", 0) == 0);
    MOTE_CHECK(requests[2].body.find("\"channelIds\":[\"UCartist\"]") != std::string::npos);
    MOTE_CHECK(requests[3].target.rfind("/youtubei/v1/subscription/unsubscribe", 0) == 0);
    MOTE_CHECK(requests[3].body.find("\"channelIds\":[\"UCartist\"]") != std::string::npos);

    server.stop();
}

MOTE_TEST(ytmusic_client_explicit_mutations_and_history_gate) {
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&server](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/playlist/create", 0) == 0) {
            response.body = R"({"playlistId":"PLnew"})";
        } else if (request.target.rfind("/youtubei/v1/player", 0) == 0) {
            response.body = "{\"playbackTracking\":{\"videostatsPlaybackUrl\":{\"baseUrl\":\"" +
                server.baseUrl() + "/videostats/playback?docid=vid1\"}}}";
        } else if (request.target.rfind("/videostats/playback", 0) == 0) {
            response.status = 204;
            response.body.clear();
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
    YouTubeMusicClient client(http, config, "token");
    MOTE_CHECK(!client.capabilities().historyReporting);

    auto unauthenticatedReport = client.reportListening("vid1", 45000);
    MOTE_CHECK(!unauthenticatedReport.has_value());
    MOTE_CHECK_EQ(server.requests().size(), size_t(0));

    MOTE_REQUIRE(client.setLiked("vid1", true).has_value());
    MOTE_REQUIRE(client.setLiked("vid1", false).has_value());
    auto created = client.createPlaylist("Mote mix");
    MOTE_REQUIRE(created.has_value());
    MOTE_CHECK_EQ(*created, std::string("PLnew"));
    MOTE_REQUIRE(client.addTrackToPlaylist("PLnew", "vid2").has_value());
    MOTE_REQUIRE(client.removeTrackFromPlaylist("PLnew", "vid2").has_value());
    MOTE_REQUIRE(client.deletePlaylist("PLnew").has_value());

    const auto requests = server.requests();
    MOTE_REQUIRE(requests.size() == 6);
    MOTE_CHECK(requests[0].target.rfind("/youtubei/v1/like/like", 0) == 0);
    MOTE_CHECK(requests[0].body.find("\"videoId\":\"vid1\"") != std::string::npos);
    MOTE_CHECK(requests[1].target.rfind("/youtubei/v1/like/removelike", 0) == 0);
    MOTE_CHECK(requests[2].target.rfind("/youtubei/v1/playlist/create", 0) == 0);
    MOTE_CHECK(requests[2].body.find("\"privacyStatus\":\"PRIVATE\"") != std::string::npos);
    MOTE_CHECK(requests[3].target.rfind("/youtubei/v1/browse/edit_playlist", 0) == 0);
    MOTE_CHECK(requests[3].body.find("ACTION_ADD_VIDEO") != std::string::npos);
    MOTE_CHECK(requests[3].body.find("\"addedVideoId\":\"vid2\"") != std::string::npos);
    MOTE_CHECK(requests[4].body.find("ACTION_REMOVE_VIDEO_BY_VIDEO_ID") != std::string::npos);
    MOTE_CHECK(requests[5].target.rfind("/youtubei/v1/playlist/delete", 0) == 0);

    YouTubeMusicConfig historyConfig = config;
    historyConfig.allowHistoryReporting = true;
    YouTubeMusicClient historyClient(http, historyConfig, "token");
    MOTE_CHECK(historyClient.capabilities().historyReporting);
    MOTE_REQUIRE(historyClient.reportListening("vid1", 45000).has_value());
    const auto historyRequests = server.requests();
    MOTE_REQUIRE(historyRequests.size() == 8);
    MOTE_CHECK(historyRequests[6].target.rfind("/youtubei/v1/player", 0) == 0);
    MOTE_CHECK(historyRequests[6].body.find("\"videoId\":\"vid1\"") != std::string::npos);
    MOTE_CHECK(
        historyRequests[7]
            .target.rfind("/videostats/playback?docid=vid1&ver=2&c=WEB_REMIX&cpn=", 0) == 0
    );
    MOTE_CHECK_EQ(historyRequests[7].method, std::string("GET"));
    MOTE_CHECK_EQ(headerValue(historyRequests[7], "authorization"), std::string("Bearer token"));

    server.stop();
}

MOTE_TEST(ytmusic_client_reports_http_and_json_failures) {
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/search", 0) == 0) {
            if (request.body.find("badjson") != std::string::npos) {
                response.body = "{not json";
            } else if (request.body.find("servererror") != std::string::npos) {
                response.status = 503;
                response.body = "{}";
            } else {
                response.body = "{}";
            }
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    YouTubeMusicClient client(http, config, "token");

    MOTE_CHECK(!client.search("badjson", RemoteSearchFilter::Songs).has_value());
    MOTE_CHECK(!client.search("servererror", RemoteSearchFilter::Songs).has_value());
    auto empty = client.search("empty", RemoteSearchFilter::Songs);
    MOTE_REQUIRE(empty.has_value());
    MOTE_CHECK(empty->tracks.empty());

    server.stop();
}

MOTE_TEST(http_client_https_live_check_when_requested) {
    if (std::getenv("MOTE_LIVE_HTTPS_TEST") == nullptr) {
        return;
    }
    HttpClient client(false);
    HttpRequest request;
    request.url = "https://example.com/";
    request.timeoutMs = 10000;
    request.maxResponseBytes = 256 * 1024;
    auto response = client.send(request);
    MOTE_REQUIRE(response.has_value());
    MOTE_CHECK_EQ(response->status, 200L);
    MOTE_CHECK(response->body.find("Example Domain") != std::string::npos);
}

MOTE_TEST(platform_credential_store_live_check_when_requested) {
    if (std::getenv("MOTE_LIVE_CREDENTIAL_TEST") == nullptr) {
        return;
    }
    auto store = createPlatformCredentialStore();
    MOTE_REQUIRE(store != nullptr);
    MOTE_CHECK(!store->store("mote-test", "bad\naccount", "secret").has_value());
    MOTE_REQUIRE(store->store("mote-test", "alice", "top-secret-token").has_value());
    auto loaded = store->load("mote-test", "alice");
    MOTE_REQUIRE(loaded.has_value() && loaded->has_value());
    MOTE_CHECK_EQ(loaded->value(), std::string("top-secret-token"));
    MOTE_REQUIRE(store->erase("mote-test", "alice").has_value());
    auto missing = store->load("mote-test", "alice");
    MOTE_REQUIRE(missing.has_value());
    MOTE_CHECK(!missing->has_value());
}

#endif
