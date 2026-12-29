#pragma once

#include "core/outcome.hpp"
#include "remote/http/client.hpp"
#include "remote/ytmusic/mod.hpp"

#include <string>
#include <vector>

namespace mote {

Outcome<RemoteSearchPage>
parseSearchResponse(const HttpResponse& response, RemoteSearchFilter filter);
Outcome<RemoteAlbumList> parseAlbumListResponse(const HttpResponse& response);
Outcome<RemoteArtistList> parseArtistListResponse(const HttpResponse& response);
Outcome<RemotePage> parseTracksPage(const HttpResponse& response, int limit);
Outcome<RemotePlaylistPage> parsePlaylistsResponse(const HttpResponse& response);
Outcome<RemoteWatchPlaylist> parseWatchPlaylistResponse(const HttpResponse& response);
Outcome<std::string> parseLyricsResponse(const HttpResponse& response);
Outcome<RemoteAccount> parseAccountResponse(const HttpResponse& response);
Outcome<std::string> parseVisitorDataResponse(const HttpResponse& response);
Outcome<RemoteAudioStream>
parsePlayerAudioResponse(const HttpResponse& response, int64_t fallbackDurationMs);
Outcome<std::string> parseCreatedPlaylistId(const HttpResponse& response);
Outcome<std::string> parsePlaybackTrackingUrl(const HttpResponse& response);
Outcome<std::string> generateClientPlaybackNonce();

}
