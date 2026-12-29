#include "platform/mpris.hpp"

#include "core/clock.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#ifdef MOTE_HAVE_DBUS
#include <dbus/dbus.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace mote {

namespace {

#ifdef MOTE_HAVE_DBUS

constexpr const char* kObjectPath = "/org/mpris/MediaPlayer2";
constexpr const char* kBusName = "org.mpris.MediaPlayer2.mote";
constexpr const char* kRootInterface = "org.mpris.MediaPlayer2";
constexpr const char* kPlayerInterface = "org.mpris.MediaPlayer2.Player";
constexpr const char* kPropertiesInterface = "org.freedesktop.DBus.Properties";
constexpr const char* kIntrospectInterface = "org.freedesktop.DBus.Introspectable";

std::string trackObjectPath(const std::string& trackId) {
    if (trackId.empty()) {
        return "/org/mote/Mote/Track/0";
    }
    static constexpr char kHexDigits[] = "0123456789abcdef";
    std::string path = "/org/mote/Mote/Track/";
    path.reserve(path.size() + trackId.size() * 3);
    for (const auto raw : trackId) {
        const auto character = static_cast<unsigned char>(raw);
        if ((character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
            (character >= '0' && character <= '9')) {
            path.push_back(raw);
        } else {
            path.push_back('_');
            path.push_back(kHexDigits[(character >> 4) & 0x0F]);
            path.push_back(kHexDigits[character & 0x0F]);
        }
    }
    return path;
}

__unsafe void appendVariantString(DBusMessageIter* iter, const char* value) {
    DBusMessageIter variant;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &value);
    dbus_message_iter_close_container(iter, &variant);
}

__unsafe void appendVariantBool(DBusMessageIter* iter, bool value) {
    dbus_bool_t stored = value ? TRUE : FALSE;
    DBusMessageIter variant;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "b", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_BOOLEAN, &stored);
    dbus_message_iter_close_container(iter, &variant);
}

__unsafe void appendVariantDouble(DBusMessageIter* iter, double value) {
    DBusMessageIter variant;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "d", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_DOUBLE, &value);
    dbus_message_iter_close_container(iter, &variant);
}

__unsafe void appendVariantInt64(DBusMessageIter* iter, int64_t value) {
    dbus_int64_t stored = value;
    DBusMessageIter variant;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "x", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_INT64, &stored);
    dbus_message_iter_close_container(iter, &variant);
}

__unsafe void
appendVariantStringArray(DBusMessageIter* iter, const std::vector<std::string>& values) {
    DBusMessageIter variant;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "as", &variant);
    DBusMessageIter array;
    dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "s", &array);
    for (const auto& value : values) {
        const char* pointer = value.c_str();
        dbus_message_iter_append_basic(&array, DBUS_TYPE_STRING, &pointer);
    }
    dbus_message_iter_close_container(&variant, &array);
    dbus_message_iter_close_container(iter, &variant);
}

__unsafe void appendVariantObjectPath(DBusMessageIter* iter, const std::string& value) {
    DBusMessageIter variant;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "o", &variant);
    const char* pointer = value.c_str();
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_OBJECT_PATH, &pointer);
    dbus_message_iter_close_container(iter, &variant);
}

__unsafe void openDictEntry(DBusMessageIter* container, const char* key, DBusMessageIter* entry) {
    dbus_message_iter_open_container(container, DBUS_TYPE_DICT_ENTRY, nullptr, entry);
    dbus_message_iter_append_basic(entry, DBUS_TYPE_STRING, &key);
}

__unsafe void appendMetadataVariant(DBusMessageIter* iter, const MprisSnapshot& snapshot) {
    DBusMessageIter variant;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "a{sv}", &variant);
    DBusMessageIter dict;
    dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "{sv}", &dict);

    {
        DBusMessageIter entry;

        openDictEntry(&dict, "mpris:trackid", &entry);
        appendVariantObjectPath(&entry, trackObjectPath(snapshot.trackId));
        dbus_message_iter_close_container(&dict, &entry);
    }
    {
        DBusMessageIter entry;

        openDictEntry(&dict, "mpris:length", &entry);
        appendVariantInt64(&entry, snapshot.durationMs * 1000);
        dbus_message_iter_close_container(&dict, &entry);
    }
    {
        DBusMessageIter entry;

        openDictEntry(&dict, "xesam:title", &entry);
        const char* title = snapshot.title.c_str();
        appendVariantString(&entry, title);
        dbus_message_iter_close_container(&dict, &entry);
    }
    {
        DBusMessageIter entry;

        openDictEntry(&dict, "xesam:artist", &entry);
        appendVariantStringArray(&entry, {snapshot.artist});
        dbus_message_iter_close_container(&dict, &entry);
    }
    {
        DBusMessageIter entry;

        openDictEntry(&dict, "xesam:album", &entry);
        const char* album = snapshot.album.c_str();
        appendVariantString(&entry, album);
        dbus_message_iter_close_container(&dict, &entry);
    }

    dbus_message_iter_close_container(&variant, &dict);
    dbus_message_iter_close_container(iter, &variant);
}

const char* loopStatusString(int mode) {
    if (mode == 1) {
        return "Playlist";
    }
    if (mode == 2) {
        return "Track";
    }
    return "None";
}

const char* playbackStatusString(const MprisSnapshot& snapshot) {
    if (snapshot.playing) {
        return "Playing";
    }
    if (snapshot.paused) {
        return "Paused";
    }
    return "Stopped";
}

int64_t currentPositionUs(const MprisSnapshot& stored, int64_t nowMs) {
    int64_t positionMs = stored.positionMs;
    if (stored.playing && stored.capturedAtMs > 0) {
        positionMs += std::max<int64_t>(0, nowMs - stored.capturedAtMs);
    }
    if (stored.durationMs > 0) {
        positionMs = std::min(positionMs, stored.durationMs);
    }
    return std::max<int64_t>(0, positionMs) * 1000;
}

#endif

}

struct __unsafe MprisService::Impl {
#ifdef MOTE_HAVE_DBUS
    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    DBusConnection* connection = nullptr;
    int wakeRead = -1;
    int wakeWrite = -1;
    std::thread thread;
    std::atomic<bool> running{false};
    CommandCallback callback;

    std::mutex mutex;
    MprisSnapshot snapshot;
    MprisSnapshot lastSent;
    bool haveLastSent = false;
    bool pendingProperties = false;
    bool pendingSeeked = false;
    int64_t seekedPositionUs = 0;
    bool failed = false;
    std::string failureMessage;

    __unsafe static DBusHandlerResult
    messageHandler(DBusConnection* connection, DBusMessage* message, void* userData);

    __unsafe void writeWake() {
        if (wakeWrite >= 0) {
            const char byte = 1;
            const auto result = ::write(wakeWrite, &byte, 1);
            (void)result;
        }
    }

    __unsafe void drainWake() {
        char buffer[64] = {};
        while (wakeRead >= 0 && ::read(wakeRead, buffer, sizeof(buffer)) > 0) {
        }
    }

    __unsafe void sendPropertiesChanged(
        DBusConnection* bus,
        const MprisSnapshot& current,
        const MprisSnapshot& previous,
        bool havePrevious
    ) {
        const auto changed = [&](bool different) { return !havePrevious || different; };
        const bool playingChanged = changed(
            current.playing != previous.playing || current.paused != previous.paused ||
            current.stopped != previous.stopped
        );
        const bool metadataChanged = changed(
            current.trackId != previous.trackId || current.title != previous.title ||
            current.artist != previous.artist || current.album != previous.album ||
            current.durationMs != previous.durationMs
        );
        const bool volumeChanged = changed(current.volumePercent != previous.volumePercent);
        const bool shuffleChanged = changed(current.shuffle != previous.shuffle);
        const bool loopChanged = changed(current.loopMode != previous.loopMode);
        const bool nextChanged = changed(current.canGoNext != previous.canGoNext);
        const bool previousChanged = changed(current.canGoPrevious != previous.canGoPrevious);
        if (!playingChanged && !metadataChanged && !volumeChanged && !shuffleChanged &&
            !loopChanged && !nextChanged && !previousChanged) {
            return;
        }

        DBusMessage* signal =
            dbus_message_new_signal(kObjectPath, kPropertiesInterface, "PropertiesChanged");
        if (signal == nullptr) {
            return;
        }
        DBusMessageIter iter;
        dbus_message_iter_init_append(signal, &iter);
        const char* interfaceName = kPlayerInterface;
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &interfaceName);
        DBusMessageIter dict;
        dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);

        if (playingChanged) {
            DBusMessageIter entry;

            openDictEntry(&dict, "PlaybackStatus", &entry);
            appendVariantString(&entry, playbackStatusString(current));
            dbus_message_iter_close_container(&dict, &entry);
        }
        if (loopChanged) {
            DBusMessageIter entry;

            openDictEntry(&dict, "LoopStatus", &entry);
            appendVariantString(&entry, loopStatusString(current.loopMode));
            dbus_message_iter_close_container(&dict, &entry);
        }
        if (shuffleChanged) {
            DBusMessageIter entry;

            openDictEntry(&dict, "Shuffle", &entry);
            appendVariantBool(&entry, current.shuffle);
            dbus_message_iter_close_container(&dict, &entry);
        }
        if (metadataChanged) {
            DBusMessageIter entry;

            openDictEntry(&dict, "Metadata", &entry);
            appendMetadataVariant(&entry, current);
            dbus_message_iter_close_container(&dict, &entry);
        }
        if (volumeChanged) {
            DBusMessageIter entry;

            openDictEntry(&dict, "Volume", &entry);
            appendVariantDouble(&entry, static_cast<double>(current.volumePercent) / 100.0);
            dbus_message_iter_close_container(&dict, &entry);
        }
        if (nextChanged) {
            DBusMessageIter entry;

            openDictEntry(&dict, "CanGoNext", &entry);
            appendVariantBool(&entry, current.canGoNext);
            dbus_message_iter_close_container(&dict, &entry);
        }
        if (previousChanged) {
            DBusMessageIter entry;

            openDictEntry(&dict, "CanGoPrevious", &entry);
            appendVariantBool(&entry, current.canGoPrevious);
            dbus_message_iter_close_container(&dict, &entry);
        }
        dbus_message_iter_close_container(&iter, &dict);
        DBusMessageIter invalid;
        dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "s", &invalid);
        dbus_message_iter_close_container(&iter, &invalid);
        dbus_connection_send(bus, signal, nullptr);
        dbus_message_unref(signal);
    }

    __unsafe void sendSeeked(DBusConnection* bus, int64_t positionUs) {
        DBusMessage* signal = dbus_message_new_signal(kObjectPath, kPlayerInterface, "Seeked");
        if (signal == nullptr) {
            return;
        }
        DBusMessageIter iter;
        dbus_message_iter_init_append(signal, &iter);
        dbus_int64_t payload = positionUs;
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT64, &payload);
        dbus_connection_send(bus, signal, nullptr);
        dbus_message_unref(signal);
    }

    __unsafe void
    appendAllProperties(DBusMessageIter* array, MprisSnapshot current, int64_t nowMs) {

        {
            DBusMessageIter entry;

            openDictEntry(array, "PlaybackStatus", &entry);
            appendVariantString(&entry, playbackStatusString(current));
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "LoopStatus", &entry);
            appendVariantString(&entry, loopStatusString(current.loopMode));
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "Rate", &entry);
            appendVariantDouble(&entry, 1.0);
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "Shuffle", &entry);
            appendVariantBool(&entry, current.shuffle);
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "Metadata", &entry);
            appendMetadataVariant(&entry, current);
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "Volume", &entry);
            appendVariantDouble(&entry, static_cast<double>(current.volumePercent) / 100.0);
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "Position", &entry);
            appendVariantInt64(&entry, currentPositionUs(current, nowMs));
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "MinimumRate", &entry);
            appendVariantDouble(&entry, 1.0);
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "MaximumRate", &entry);
            appendVariantDouble(&entry, 1.0);
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "CanGoNext", &entry);
            appendVariantBool(&entry, current.canGoNext);
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "CanGoPrevious", &entry);
            appendVariantBool(&entry, current.canGoPrevious);
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "CanPlay", &entry);
            appendVariantBool(&entry, true);
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "CanPause", &entry);
            appendVariantBool(&entry, true);
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "CanSeek", &entry);
            appendVariantBool(&entry, true);
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "CanControl", &entry);
            appendVariantBool(&entry, true);
            dbus_message_iter_close_container(array, &entry);
        }
    }

    __unsafe void appendRootProperties(DBusMessageIter* array) {

        {
            DBusMessageIter entry;

            openDictEntry(array, "CanQuit", &entry);
            appendVariantBool(&entry, true);
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "CanRaise", &entry);
            appendVariantBool(&entry, true);
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "HasTrackList", &entry);
            appendVariantBool(&entry, false);
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "Identity", &entry);
            appendVariantString(&entry, "Mote");
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "DesktopEntry", &entry);
            appendVariantString(&entry, "mote");
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "SupportedUriSchemes", &entry);
            appendVariantStringArray(&entry, {});
            dbus_message_iter_close_container(array, &entry);
        }
        {
            DBusMessageIter entry;

            openDictEntry(array, "SupportedMimeTypes", &entry);
            appendVariantStringArray(
                &entry,
                {"audio/mpeg", "audio/flac", "audio/ogg", "audio/opus", "audio/wav"}
            );
            dbus_message_iter_close_container(array, &entry);
        }
    }

    __unsafe void handleMessage(DBusConnection* bus, DBusMessage* message) {
        const auto sendReply = [&](DBusMessage* reply) {
            if (reply != nullptr) {
                dbus_connection_send(bus, reply, nullptr);
                dbus_message_unref(reply);
                dbus_connection_flush(bus);
            }
        };
        const auto sendError = [&](const char* name, const char* text) {
            sendReply(dbus_message_new_error(message, name, text));
        };
        const auto sendEmpty = [&]() { sendReply(dbus_message_new_method_return(message)); };

        const char* interfaceName = dbus_message_get_interface(message);
        const char* member = dbus_message_get_member(message);
        if (interfaceName == nullptr || member == nullptr) {
            return;
        }

        if (std::strcmp(interfaceName, kIntrospectInterface) == 0 &&
            std::strcmp(member, "Introspect") == 0) {
            DBusMessage* reply = dbus_message_new_method_return(message);
            if (reply != nullptr) {
                DBusMessageIter iter;
                dbus_message_iter_init_append(reply, &iter);
                const std::string xml =
                    R"XML(<!DOCTYPE node PUBLIC "-//freedesktop//DTD D-BUS Object Introspection 1.0//EN"
"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd">
<node>
  <interface name="org.freedesktop.DBus.Properties">
    <method name="Get"><arg name="interface" type="s" direction="in"/><arg name="property" type="s" direction="in"/><arg name="value" type="v" direction="out"/></method>
    <method name="GetAll"><arg name="interface" type="s" direction="in"/><arg name="properties" type="a{sv}" direction="out"/></method>
    <method name="Set"><arg name="interface" type="s" direction="in"/><arg name="property" type="s" direction="in"/><arg name="value" type="v" direction="in"/></method>
    <signal name="PropertiesChanged"><arg name="interface" type="s"/><arg name="changed_properties" type="a{sv}"/><arg name="invalidated_properties" type="as"/></signal>
  </interface>
  <interface name="org.freedesktop.DBus.Introspectable">
    <method name="Introspect"><arg name="xml_data" type="s" direction="out"/></method>
  </interface>
  <interface name="org.mpris.MediaPlayer2">
    <method name="Raise"/><method name="Quit"/>
    <property name="CanQuit" type="b" access="read"/><property name="CanRaise" type="b" access="read"/>
    <property name="HasTrackList" type="b" access="read"/><property name="Identity" type="s" access="read"/>
    <property name="DesktopEntry" type="s" access="read"/><property name="SupportedUriSchemes" type="as" access="read"/>
    <property name="SupportedMimeTypes" type="as" access="read"/>
  </interface>
  <interface name="org.mpris.MediaPlayer2.Player">
    <method name="Next"/><method name="Previous"/><method name="Pause"/><method name="PlayPause"/><method name="Stop"/><method name="Play"/>
    <method name="Seek"><arg name="Offset" type="x" direction="in"/></method>
    <method name="SetPosition"><arg name="TrackId" type="o" direction="in"/><arg name="Position" type="x" direction="in"/></method>
    <method name="OpenUri"><arg name="Uri" type="s" direction="in"/></method>
    <property name="PlaybackStatus" type="s" access="read"/><property name="LoopStatus" type="s" access="readwrite"/>
    <property name="Rate" type="d" access="readwrite"/><property name="Shuffle" type="b" access="readwrite"/>
    <property name="Metadata" type="a{sv}" access="read"/><property name="Volume" type="d" access="readwrite"/>
    <property name="Position" type="x" access="read"/><property name="MinimumRate" type="d" access="read"/>
    <property name="MaximumRate" type="d" access="read"/><property name="CanGoNext" type="b" access="read"/>
    <property name="CanGoPrevious" type="b" access="read"/><property name="CanPlay" type="b" access="read"/>
    <property name="CanPause" type="b" access="read"/><property name="CanSeek" type="b" access="read"/>
    <property name="CanControl" type="b" access="read"/><signal name="Seeked"><arg name="Position" type="x"/></signal>
  </interface>
</node>
)XML";
                const char* xmlPointer = xml.c_str();
                dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &xmlPointer);
                sendReply(reply);
            }
            return;
        }
        if (std::strcmp(interfaceName, "org.freedesktop.DBus.Peer") == 0 &&
            std::strcmp(member, "Ping") == 0) {
            sendEmpty();
            return;
        }

        if (std::strcmp(interfaceName, kPropertiesInterface) == 0) {
            if (std::strcmp(member, "Get") == 0) {
                const char* requestedInterface = nullptr;
                const char* property = nullptr;
                DBusMessageIter args;
                if (!dbus_message_iter_init(message, &args) ||
                    dbus_message_iter_get_arg_type(&args) != DBUS_TYPE_STRING) {
                    sendError(DBUS_ERROR_INVALID_ARGS, "missing interface");
                    return;
                }
                dbus_message_iter_get_basic(&args, &requestedInterface);
                dbus_message_iter_next(&args);
                if (dbus_message_iter_get_arg_type(&args) != DBUS_TYPE_STRING) {
                    sendError(DBUS_ERROR_INVALID_ARGS, "missing property");
                    return;
                }
                dbus_message_iter_get_basic(&args, &property);

                MprisSnapshot current;
                {
                    std::lock_guard lock(mutex);
                    current = snapshot;
                }
                const int64_t nowMs = monotonicMs();
                DBusMessage* reply = dbus_message_new_method_return(message);
                if (reply == nullptr) {
                    return;
                }
                DBusMessageIter out;
                dbus_message_iter_init_append(reply, &out);
                bool found = true;
                if (std::strcmp(requestedInterface, kRootInterface) == 0) {
                    if (std::strcmp(property, "CanQuit") == 0) {
                        appendVariantBool(&out, true);
                    } else if (std::strcmp(property, "CanRaise") == 0) {
                        appendVariantBool(&out, true);
                    } else if (std::strcmp(property, "HasTrackList") == 0) {
                        appendVariantBool(&out, false);
                    } else if (std::strcmp(property, "Identity") == 0) {
                        appendVariantString(&out, "Mote");
                    } else if (std::strcmp(property, "DesktopEntry") == 0) {
                        appendVariantString(&out, "mote");
                    } else if (std::strcmp(property, "SupportedUriSchemes") == 0) {
                        appendVariantStringArray(&out, {});
                    } else if (std::strcmp(property, "SupportedMimeTypes") == 0) {
                        appendVariantStringArray(
                            &out,
                            {"audio/mpeg", "audio/flac", "audio/ogg", "audio/opus", "audio/wav"}
                        );
                    } else {
                        found = false;
                    }
                } else if (std::strcmp(requestedInterface, kPlayerInterface) == 0) {
                    if (std::strcmp(property, "PlaybackStatus") == 0) {
                        appendVariantString(&out, playbackStatusString(current));
                    } else if (std::strcmp(property, "LoopStatus") == 0) {
                        appendVariantString(&out, loopStatusString(current.loopMode));
                    } else if (std::strcmp(property, "Rate") == 0) {
                        appendVariantDouble(&out, 1.0);
                    } else if (std::strcmp(property, "Shuffle") == 0) {
                        appendVariantBool(&out, current.shuffle);
                    } else if (std::strcmp(property, "Metadata") == 0) {
                        appendMetadataVariant(&out, current);
                    } else if (std::strcmp(property, "Volume") == 0) {
                        appendVariantDouble(
                            &out,
                            static_cast<double>(current.volumePercent) / 100.0
                        );
                    } else if (std::strcmp(property, "Position") == 0) {
                        appendVariantInt64(&out, currentPositionUs(current, nowMs));
                    } else if (
                        std::strcmp(property, "MinimumRate") == 0 ||
                        std::strcmp(property, "MaximumRate") == 0
                    ) {
                        appendVariantDouble(&out, 1.0);
                    } else if (std::strcmp(property, "CanGoNext") == 0) {
                        appendVariantBool(&out, current.canGoNext);
                    } else if (std::strcmp(property, "CanGoPrevious") == 0) {
                        appendVariantBool(&out, current.canGoPrevious);
                    } else if (
                        std::strcmp(property, "CanPlay") == 0 ||
                        std::strcmp(property, "CanPause") == 0 ||
                        std::strcmp(property, "CanSeek") == 0 ||
                        std::strcmp(property, "CanControl") == 0
                    ) {
                        appendVariantBool(&out, true);
                    } else {
                        found = false;
                    }
                } else {
                    found = false;
                }
                if (!found) {
                    dbus_message_unref(reply);
                    sendError(DBUS_ERROR_INVALID_ARGS, "unknown property");
                    return;
                }
                sendReply(reply);
                return;
            }
            if (std::strcmp(member, "GetAll") == 0) {
                const char* requestedInterface = nullptr;
                DBusMessageIter args;
                if (!dbus_message_iter_init(message, &args) ||
                    dbus_message_iter_get_arg_type(&args) != DBUS_TYPE_STRING) {
                    sendError(DBUS_ERROR_INVALID_ARGS, "missing interface");
                    return;
                }
                dbus_message_iter_get_basic(&args, &requestedInterface);
                MprisSnapshot current;
                {
                    std::lock_guard lock(mutex);
                    current = snapshot;
                }
                DBusMessage* reply = dbus_message_new_method_return(message);
                if (reply == nullptr) {
                    return;
                }
                DBusMessageIter out;
                dbus_message_iter_init_append(reply, &out);
                DBusMessageIter array;
                dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "{sv}", &array);
                if (std::strcmp(requestedInterface, kRootInterface) == 0) {
                    appendRootProperties(&array);
                } else if (std::strcmp(requestedInterface, kPlayerInterface) == 0) {
                    appendAllProperties(&array, current, monotonicMs());
                }
                dbus_message_iter_close_container(&out, &array);
                sendReply(reply);
                return;
            }
            if (std::strcmp(member, "Set") == 0) {
                const char* requestedInterface = nullptr;
                const char* property = nullptr;
                DBusMessageIter args;
                if (!dbus_message_iter_init(message, &args) ||
                    dbus_message_iter_get_arg_type(&args) != DBUS_TYPE_STRING) {
                    sendError(DBUS_ERROR_INVALID_ARGS, "missing interface");
                    return;
                }
                dbus_message_iter_get_basic(&args, &requestedInterface);
                dbus_message_iter_next(&args);
                if (dbus_message_iter_get_arg_type(&args) != DBUS_TYPE_STRING) {
                    sendError(DBUS_ERROR_INVALID_ARGS, "missing property");
                    return;
                }
                dbus_message_iter_get_basic(&args, &property);
                dbus_message_iter_next(&args);
                if (dbus_message_iter_get_arg_type(&args) != DBUS_TYPE_VARIANT) {
                    sendError(DBUS_ERROR_INVALID_ARGS, "missing value");
                    return;
                }
                DBusMessageIter variant;
                dbus_message_iter_recurse(&args, &variant);
                if (std::strcmp(requestedInterface, kPlayerInterface) != 0) {
                    sendError(DBUS_ERROR_PROPERTY_READ_ONLY, "property is read-only");
                    return;
                }
                if (std::strcmp(property, "Volume") == 0) {
                    if (dbus_message_iter_get_arg_type(&variant) != DBUS_TYPE_DOUBLE) {
                        sendError(DBUS_ERROR_INVALID_ARGS, "volume must be a double");
                        return;
                    }
                    double value = 0.0;
                    dbus_message_iter_get_basic(&variant, &value);
                    const int percent =
                        static_cast<int>(std::lround(std::clamp(value, 0.0, 1.0) * 100.0));
                    if (callback) {
                        callback(MprisCommand::SetVolumePercent, percent);
                    }
                    sendEmpty();
                    return;
                }
                if (std::strcmp(property, "Shuffle") == 0) {
                    if (dbus_message_iter_get_arg_type(&variant) != DBUS_TYPE_BOOLEAN) {
                        sendError(DBUS_ERROR_INVALID_ARGS, "shuffle must be a boolean");
                        return;
                    }
                    dbus_bool_t value = FALSE;
                    dbus_message_iter_get_basic(&variant, &value);
                    if (callback) {
                        callback(MprisCommand::SetShuffle, value ? 1 : 0);
                    }
                    sendEmpty();
                    return;
                }
                if (std::strcmp(property, "LoopStatus") == 0) {
                    if (dbus_message_iter_get_arg_type(&variant) != DBUS_TYPE_STRING) {
                        sendError(DBUS_ERROR_INVALID_ARGS, "LoopStatus must be a string");
                        return;
                    }
                    const char* value = nullptr;
                    dbus_message_iter_get_basic(&variant, &value);
                    int mode = 0;
                    if (value != nullptr && std::strcmp(value, "Playlist") == 0) {
                        mode = 1;
                    } else if (value != nullptr && std::strcmp(value, "Track") == 0) {
                        mode = 2;
                    } else if (value != nullptr && std::strcmp(value, "None") != 0) {
                        sendError(DBUS_ERROR_INVALID_ARGS, "invalid LoopStatus");
                        return;
                    }
                    if (callback) {
                        callback(MprisCommand::SetLoopMode, mode);
                    }
                    sendEmpty();
                    return;
                }
                if (std::strcmp(property, "Rate") == 0) {
                    sendEmpty();
                    return;
                }
                sendError(DBUS_ERROR_PROPERTY_READ_ONLY, "property is read-only");
                return;
            }
        }

        if (std::strcmp(interfaceName, kRootInterface) == 0) {
            if (std::strcmp(member, "Raise") == 0) {
                if (callback) {
                    callback(MprisCommand::Raise, 0);
                }
                sendEmpty();
                return;
            }
            if (std::strcmp(member, "Quit") == 0) {
                if (callback) {
                    callback(MprisCommand::Quit, 0);
                }
                sendEmpty();
                return;
            }
        }

        if (std::strcmp(interfaceName, kPlayerInterface) == 0) {
            if (std::strcmp(member, "Next") == 0) {
                if (callback) {
                    callback(MprisCommand::Next, 0);
                }
                sendEmpty();
                return;
            }
            if (std::strcmp(member, "Previous") == 0) {
                if (callback) {
                    callback(MprisCommand::Previous, 0);
                }
                sendEmpty();
                return;
            }
            if (std::strcmp(member, "Pause") == 0) {
                if (callback) {
                    callback(MprisCommand::Pause, 0);
                }
                sendEmpty();
                return;
            }
            if (std::strcmp(member, "PlayPause") == 0) {
                if (callback) {
                    callback(MprisCommand::PlayPause, 0);
                }
                sendEmpty();
                return;
            }
            if (std::strcmp(member, "Stop") == 0) {
                if (callback) {
                    callback(MprisCommand::Stop, 0);
                }
                sendEmpty();
                return;
            }
            if (std::strcmp(member, "Play") == 0) {
                if (callback) {
                    callback(MprisCommand::Play, 0);
                }
                sendEmpty();
                return;
            }
            if (std::strcmp(member, "Seek") == 0) {
                dbus_int64_t offset = 0;
                DBusMessageIter args;
                if (dbus_message_iter_init(message, &args) &&
                    dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_INT64) {
                    dbus_message_iter_get_basic(&args, &offset);
                    if (callback) {
                        callback(MprisCommand::SeekRelativeMs, offset / 1000);
                    }
                    sendEmpty();
                } else {
                    sendError(DBUS_ERROR_INVALID_ARGS, "missing offset");
                }
                return;
            }
            if (std::strcmp(member, "SetPosition") == 0) {
                const char* trackId = nullptr;
                dbus_int64_t position = 0;
                DBusMessageIter args;
                if (dbus_message_iter_init(message, &args) &&
                    dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_OBJECT_PATH) {
                    dbus_message_iter_get_basic(&args, &trackId);
                    dbus_message_iter_next(&args);
                    if (dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_INT64) {
                        dbus_message_iter_get_basic(&args, &position);
                        std::lock_guard lock(mutex);
                        if (trackId != nullptr && trackObjectPath(snapshot.trackId) == trackId) {
                            if (callback) {
                                callback(MprisCommand::SeekToMs, position / 1000);
                            }
                        }
                        sendEmpty();
                        return;
                    }
                }
                sendError(DBUS_ERROR_INVALID_ARGS, "invalid SetPosition arguments");
                return;
            }
            if (std::strcmp(member, "OpenUri") == 0) {
                sendError(DBUS_ERROR_NOT_SUPPORTED, "OpenUri is not supported");
                return;
            }
        }

        sendError(DBUS_ERROR_UNKNOWN_METHOD, "unknown method");
    }

    __unsafe void run() {
        DBusConnection* bus = connection;
        while (running.load(std::memory_order_acquire)) {
            MprisSnapshot current;
            MprisSnapshot previous;
            bool havePrevious = false;
            bool haveProperties = false;
            bool haveSeeked = false;
            int64_t seekedPosition = 0;
            {
                std::lock_guard lock(mutex);
                current = snapshot;
                previous = lastSent;
                havePrevious = haveLastSent;
                haveProperties = pendingProperties;
                pendingProperties = false;
                haveSeeked = pendingSeeked;
                pendingSeeked = false;
                seekedPosition = seekedPositionUs;
            }
            if (haveProperties) {
                sendPropertiesChanged(bus, current, previous, havePrevious);
                {
                    std::lock_guard lock(mutex);
                    lastSent = current;
                    haveLastSent = true;
                }
            }
            if (haveSeeked) {
                sendSeeked(bus, seekedPosition);
            }
            dbus_connection_flush(bus);

            int dbusFd = -1;
            dbus_connection_get_unix_fd(bus, &dbusFd);
            pollfd descriptors[2] = {};
            descriptors[0].fd = dbusFd;
            descriptors[0].events = POLLIN;
            descriptors[1].fd = wakeRead;
            descriptors[1].events = POLLIN;
            const auto ready = ::poll(descriptors, 2, -1);
            if (ready < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            if (descriptors[1].revents & POLLIN) {
                drainWake();
            }
            if (descriptors[0].revents & (POLLIN | POLLERR | POLLHUP)) {
                if (!dbus_connection_read_write_dispatch(bus, 0)) {
                    break;
                }
                while (dbus_connection_dispatch(bus) == DBUS_DISPATCH_DATA_REMAINS) {
                }
                dbus_connection_flush(bus);
            }
        }
    }

    __unsafe ~Impl() {
        stop();
    }

    __unsafe void stop() {
        if (running.exchange(false, std::memory_order_acq_rel)) {
            writeWake();
            if (thread.joinable()) {
                thread.join();
            }
        }
        if (connection != nullptr) {
            dbus_connection_unregister_object_path(connection, kObjectPath);
            dbus_bus_release_name(connection, kBusName, nullptr);
            dbus_connection_close(connection);
            dbus_connection_unref(connection);
            connection = nullptr;
        }
        if (wakeRead >= 0) {
            ::close(wakeRead);
            wakeRead = -1;
        }
        if (wakeWrite >= 0) {
            ::close(wakeWrite);
            wakeWrite = -1;
        }
    }
#else
    __unsafe void stop() {
    }

    __unsafe void run() {
    }

    ~Impl() = default;
#endif
};

#ifdef MOTE_HAVE_DBUS

__unsafe DBusHandlerResult MprisService::Impl::messageHandler(
    DBusConnection* connection,
    DBusMessage* message,
    void* userData
) {
    if (dbus_message_get_type(message) != DBUS_MESSAGE_TYPE_METHOD_CALL) {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    auto* impl = static_cast<Impl*>(userData);
    reinterpret_cast<Impl*>(impl)->handleMessage(connection, message);
    return DBUS_HANDLER_RESULT_HANDLED;
}

#endif

__unsafe MprisService::MprisService() : impl(reinterpret_cast<std::intptr_t>(new Impl())) {
}

__unsafe MprisService::~MprisService() {
    stop();
    delete reinterpret_cast<Impl*>(impl);
    impl = 0;
}

__unsafe Outcome<void> MprisService::start(CommandCallback callback) {
#ifndef MOTE_HAVE_DBUS
    (void)callback;
    return failure("MPRIS support was not built");
#else
    stop();
    reinterpret_cast<Impl*>(impl)->callback = std::move(callback);

    DBusError error;
    dbus_error_init(&error);
    reinterpret_cast<Impl*>(impl)->connection = dbus_bus_get_private(DBUS_BUS_SESSION, &error);
    if (reinterpret_cast<Impl*>(impl)->connection == nullptr) {
        const std::string message = error.message != nullptr ? error.message : "no session bus";
        dbus_error_free(&error);
        return failure("cannot connect to session bus: " + message);
    }
    dbus_connection_set_exit_on_disconnect(reinterpret_cast<Impl*>(impl)->connection, FALSE);

    const int result = dbus_bus_request_name(
        reinterpret_cast<Impl*>(impl)->connection,
        kBusName,
        DBUS_NAME_FLAG_DO_NOT_QUEUE,
        &error
    );
    if (dbus_error_is_set(&error) || result != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) {
        const std::string message = error.message != nullptr ? error.message : "name already taken";
        dbus_error_free(&error);
        reinterpret_cast<Impl*>(impl)->stop();
        return failure("cannot acquire MPRIS bus name: " + message);
    }

    static const DBusObjectPathVTable vtable = {
        nullptr,
        &Impl::messageHandler,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
    };
    if (!dbus_connection_register_object_path(
            reinterpret_cast<Impl*>(impl)->connection,
            kObjectPath,
            &vtable,
            reinterpret_cast<Impl*>(impl)
        )) {
        reinterpret_cast<Impl*>(impl)->stop();
        return failure("cannot register MPRIS object path");
    }

    int descriptors[2] = {-1, -1};
    if (::pipe(descriptors) != 0) {
        reinterpret_cast<Impl*>(impl)->stop();
        return failure("cannot create MPRIS wake pipe");
    }
    reinterpret_cast<Impl*>(impl)->wakeRead = descriptors[0];
    reinterpret_cast<Impl*>(impl)->wakeWrite = descriptors[1];
    const int flagsRead = ::fcntl(reinterpret_cast<Impl*>(impl)->wakeRead, F_GETFL, 0);
    const int flagsWrite = ::fcntl(reinterpret_cast<Impl*>(impl)->wakeWrite, F_GETFL, 0);
    if (flagsRead >= 0) {
        ::fcntl(reinterpret_cast<Impl*>(impl)->wakeRead, F_SETFL, flagsRead | O_NONBLOCK);
    }
    if (flagsWrite >= 0) {
        ::fcntl(reinterpret_cast<Impl*>(impl)->wakeWrite, F_SETFL, flagsWrite | O_NONBLOCK);
    }

    reinterpret_cast<Impl*>(impl)->running.store(true, std::memory_order_release);
    reinterpret_cast<Impl*>(impl)->thread = std::thread(&Impl::run, reinterpret_cast<Impl*>(impl));
    dbus_connection_flush(reinterpret_cast<Impl*>(impl)->connection);
    return {};
#endif
}

__unsafe void MprisService::stop() {
    reinterpret_cast<Impl*>(impl)->stop();
}

__unsafe void MprisService::update(const MprisSnapshot& snapshot) {
#ifdef MOTE_HAVE_DBUS
    {
        std::lock_guard lock(reinterpret_cast<Impl*>(impl)->mutex);
        const auto& old = reinterpret_cast<Impl*>(impl)->snapshot;
        const bool same = old.hasTrack == snapshot.hasTrack && old.playing == snapshot.playing &&
            old.paused == snapshot.paused && old.stopped == snapshot.stopped &&
            old.trackId == snapshot.trackId && old.title == snapshot.title &&
            old.artist == snapshot.artist && old.album == snapshot.album &&
            old.positionMs == snapshot.positionMs && old.durationMs == snapshot.durationMs &&
            old.canGoNext == snapshot.canGoNext && old.canGoPrevious == snapshot.canGoPrevious &&
            old.volumePercent == snapshot.volumePercent && old.shuffle == snapshot.shuffle &&
            old.loopMode == snapshot.loopMode;
        if (same) {
            return;
        }
        reinterpret_cast<Impl*>(impl)->snapshot = snapshot;
        reinterpret_cast<Impl*>(impl)->snapshot.capturedAtMs = monotonicMs();
        reinterpret_cast<Impl*>(impl)->pendingProperties = true;
    }
    reinterpret_cast<Impl*>(impl)->writeWake();
#else
    (void)snapshot;
#endif
}

__unsafe void MprisService::notifySeeked(int64_t positionUs) {
#ifdef MOTE_HAVE_DBUS
    {
        std::lock_guard lock(reinterpret_cast<Impl*>(impl)->mutex);
        reinterpret_cast<Impl*>(impl)->pendingSeeked = true;
        reinterpret_cast<Impl*>(impl)->seekedPositionUs = positionUs;
    }
    reinterpret_cast<Impl*>(impl)->writeWake();
#else
    (void)positionUs;
#endif
}

__unsafe bool MprisService::isRunning() const {
#ifdef MOTE_HAVE_DBUS
    return reinterpret_cast<Impl*>(impl)->running.load(std::memory_order_acquire);
#else
    return false;
#endif
}

}
