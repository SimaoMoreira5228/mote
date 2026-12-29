#!/usr/bin/env python3

import sqlite3
import sys
import time


def main():
    database_path = sys.argv[1]
    connection = sqlite3.connect(database_path)
    connection.execute("PRAGMA foreign_keys = ON;")
    now_ms = int(time.time() * 1000)

    settings = {
        "remote_account_id": "smoke-account",
        "remote_account_name": "Smoke Tester",
        "remote_edit_enabled": "1",
        "remote_history_enabled": "1",
        "private_session": "0",
        "history_enabled": "1",
        "autoplay": "1",
        "remote_artwork": "1",
        "download_folder": "/tmp/mote-smoke-downloads",
        "oauth_client_id": "smoke-client-id",
        "renderer": "software",
    }
    connection.executemany(
        "INSERT INTO settings(key, value) VALUES (?, ?) "
        "ON CONFLICT(key) DO UPDATE SET value = excluded.value;",
        settings.items(),
    )

    kinds = [
        ("like", "video-1", "1"),
        ("like", "video-2", "0"),
        ("library", "album-1", "1"),
        ("subscription", "artist-1", "1"),
        ("playlist_create", "My Mix", "My Mix"),
        ("playlist_add", "playlist-1", "video-3"),
        ("playlist_remove", "playlist-1", "video-4"),
        ("playlist_delete", "playlist-2", "Old playlist"),
    ]
    connection.execute("DELETE FROM playlists;")
    for index in range(120):
        connection.execute(
            "INSERT INTO playlists(name, created_at, updated_at) VALUES (?, ?, ?);",
            (f"Smoke playlist {index}", now_ms - index * 1000, now_ms - index * 1000),
        )

    connection.execute("DELETE FROM scan_folders WHERE path LIKE '/tmp/mote-smoke-folder-%';")
    for index in range(12):
        connection.execute(
            "INSERT INTO scan_folders(path, added_at) VALUES (?, ?);",
            (f"/tmp/mote-smoke-folder-{index}", now_ms - index * 1000),
        )

    connection.execute("DELETE FROM remote_pending_ops;")
    for index in range(20):
        kind, target, payload = kinds[index % len(kinds)]
        if index % 3 == 0:
            state = "pending"
            last_error = None
        elif index % 3 == 1:
            state = "confirmed"
            last_error = None
        else:
            state = "failed"
            last_error = "fixture service rejected this change"
        connection.execute(
            "INSERT INTO remote_pending_ops("
            "account_id, kind, target_id, payload, state, attempts, created_at, last_error"
            ") VALUES (?, ?, ?, ?, ?, ?, ?, ?);",
            (
                "smoke-account",
                kind,
                target,
                payload,
                state,
                index % 4,
                now_ms - index * 1000,
                last_error,
            ),
        )

    connection.execute("DELETE FROM remote_cache;")
    for index in range(4):
        connection.execute(
            "INSERT INTO remote_cache("
            "cache_key, account_id, kind, fetched_at, expires_at, body, bytes"
            ") VALUES (?, ?, ?, ?, ?, ?, ?);",
            (
                f"key-{index}",
                "smoke-account",
                "search",
                now_ms,
                now_ms + 3600 * 1000,
                b'{"fixture":true}',
                len(b'{"fixture":true}'),
            ),
        )

    connection.execute("DELETE FROM remote_history_reports;")
    for index in range(6):
        connection.execute(
            "INSERT INTO remote_history_reports("
            "account_id, remote_id, started_at, listened_ms, eligible, state"
            ") VALUES (?, ?, ?, ?, ?, ?);",
            (
                "smoke-account",
                f"video-history-{index}",
                now_ms - index * 60000,
                120000,
                1,
                "pending" if index % 2 == 0 else "confirmed",
            ),
        )

    connection.commit()
    connection.close()


if __name__ == "__main__":
    main()
