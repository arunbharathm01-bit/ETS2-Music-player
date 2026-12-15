/*
 * ets2_radio_mod.dll
 *
 * In-game music player for Euro Truck Simulator 2 v1.3.0 (win_x86).
 *
 *   - SCS Telemetry SDK v1.0 plugin (scs_telemetry_init / scs_telemetry_shutdown)
 *   - miniaudio playback of .mp3 / .wav / .flac from
 *       Documents\Euro Truck Simulator 2\music\
 *   - play / pause / next / prev / volume / 10 s duration scrubbing
 *   - DX9 EndScene overlay with a scrubbable timeline (drawn with plain D3D9)
 *
 * Build: see build.sh / build.bat. Target: 32 bit Windows, PE32 DLL.
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <shlobj.h>
#include <d3d9.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "scssdk.h"
#include "scssdk_value.h"
#include "scssdk_telemetry.h"

/*
 * miniaudio is a single header C library.  Building it with a C++ compiler is
 * supported; the warnings it triggers are silenced locally so the project still
 * compiles cleanly with -Wall -Wextra.
 */
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_ENCODING
#define MA_NO_GENERATION

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wcast-function-type"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "miniaudio.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* ------------------------------------------------------------------------- */
/* Module wide state                                                         */
/* ------------------------------------------------------------------------- */

namespace {

const char *const kDllName    = "ets2_radio_mod";
const char *const kMusicSubdir = "Euro Truck Simulator 2\\music";
const char *const kMusicEnvVar = "ETS2_RADIO_MUSIC";

scs_log_t   g_log            = nullptr;
std::atomic<bool> g_initialized{false};
std::atomic<bool> g_shuttingDown{false};

/* ------------------------------------------------------------------------- */
/* Logging                                                                   */
/* ------------------------------------------------------------------------- */

void LogV(const scs_log_type_t type, const char *fmt, va_list ap)
{
    char buffer[1024];
    const int prefix = snprintf(buffer, sizeof(buffer), "[%s] ", kDllName);
    if (prefix < 0) {
        return;
    }
    vsnprintf(buffer + prefix, sizeof(buffer) - static_cast<size_t>(prefix), fmt, ap);

    if (g_log != nullptr) {
        g_log(type, buffer);
    } else {
        OutputDebugStringA(buffer);
        OutputDebugStringA("\n");
    }
}

void LogInfo(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    LogV(SCS_LOG_TYPE_message, fmt, ap);
    va_end(ap);
}

void LogWarn(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    LogV(SCS_LOG_TYPE_warning, fmt, ap);
    va_end(ap);
}

void LogError(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    LogV(SCS_LOG_TYPE_error, fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------------- */
/* Small string / path helpers                                               */
/* ------------------------------------------------------------------------- */

std::string WideToUtf8(const wchar_t *wide)
{
    if (wide == nullptr || *wide == L'\0') {
        return std::string();
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) {
        return std::string();
    }
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, &out[0], needed, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string &utf8)
{
    if (utf8.empty()) {
        return std::wstring();
    }
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (needed <= 1) {
        return std::wstring();
    }
    std::wstring out(static_cast<size_t>(needed - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, &out[0], needed);
    return out;
}

std::string ToLowerAscii(const std::string &s)
{
    std::string out(s);
    for (char &c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

bool HasMusicExtension(const std::wstring &name)
{
    const size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) {
        return false;
    }
    std::wstring ext = name.substr(dot);
    for (wchar_t &c : ext) {
        if (c >= L'A' && c <= L'Z') {
            c = static_cast<wchar_t>(c - L'A' + L'a');
        }
    }
    return ext == L".mp3" || ext == L".wav" || ext == L".flac";
}

std::string FileNameOf(const std::string &path)
{
    const size_t pos = path.find_last_of("\\/");
    if (pos == std::string::npos) {
        return path;
    }
    return path.substr(pos + 1);
}

std::string StripExtension(const std::string &name)
{
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos || dot == 0) {
        return name;
    }
    return name.substr(0, dot);
}

/* Replace everything outside printable ASCII so the bitmap font can draw it. */
std::string ToDisplayText(const std::string &utf8)
{
    std::string out;
    out.reserve(utf8.size());
    for (unsigned char c : utf8) {
        out.push_back((c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '?');
    }
    return out;
}

void FormatTime(double seconds, char *out, size_t outSize)
{
    if (!(seconds > 0.0)) {
        seconds = 0.0;
    }
    unsigned total = static_cast<unsigned>(seconds + 0.5);
    unsigned minutes = total / 60u;
    unsigned secs = total % 60u;
    if (minutes > 999u) {
        minutes = 999u;
    }
    snprintf(out, outSize, "%02u:%02u", minutes, secs);
}

std::string TruncateForWidth(const std::string &text, float maxPx, float avgCharWidth)
{
    if (avgCharWidth <= 0.0f) {
        return text;
    }
    const int maxChars = static_cast<int>(maxPx / avgCharWidth);
    if (maxChars <= 0) {
        return std::string();
    }
    if (static_cast<int>(text.size()) <= maxChars) {
        return text;
    }
    if (maxChars <= 3) {
        return text.substr(0, static_cast<size_t>(maxChars));
    }
    return text.substr(0, static_cast<size_t>(maxChars - 3)) + "...";
}
/* ------------------------------------------------------------------------- */
/* Music folder discovery                                                    */
/* ------------------------------------------------------------------------- */

bool DirectoryExists(const std::wstring &path)
{
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

void CollectMusicFiles(const std::wstring &directory, int depth,
                       std::vector<std::string> &out, size_t &budget)
{
    if (depth > 4 || budget == 0) {
        return;
    }

    WIN32_FIND_DATAW data;
    const std::wstring pattern = directory + L"\\*";
    HANDLE handle = FindFirstFileW(pattern.c_str(), &data);
    if (handle == INVALID_HANDLE_VALUE) {
        return;
    }

    do {
        if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) {
            continue;
        }
        const std::wstring full = directory + L"\\" + data.cFileName;
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            CollectMusicFiles(full, depth + 1, out, budget);
        } else if (HasMusicExtension(data.cFileName) && budget > 0) {
            out.push_back(WideToUtf8(full.c_str()));
            --budget;
        }
    } while (FindNextFileW(handle, &data) != 0);

    FindClose(handle);
}

std::wstring ResolveMusicDirectory()
{
    /* 1. Explicit override, handy for testing without touching Documents. */
    wchar_t envBuffer[MAX_PATH * 2];
    const DWORD envLen = GetEnvironmentVariableW(Utf8ToWide(kMusicEnvVar).c_str(), envBuffer,
                                                 static_cast<DWORD>(sizeof(envBuffer) / sizeof(envBuffer[0])));
    if (envLen > 0 && envLen < sizeof(envBuffer) / sizeof(envBuffer[0]) &&
        DirectoryExists(envBuffer)) {
        return std::wstring(envBuffer);
    }

    std::vector<std::wstring> candidates;

    /* 2. Documents\Euro Truck Simulator 2\music (the canonical location). */
    wchar_t documents[MAX_PATH] = { 0 };
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, documents))) {
        candidates.push_back(std::wstring(documents) + L"\\" + Utf8ToWide(kMusicSubdir));
    }

    /* 3. My Music\Euro Truck Simulator 2\music, then My Music itself. */
    wchar_t myMusic[MAX_PATH] = { 0 };
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_MYMUSIC, nullptr, SHGFP_TYPE_CURRENT, myMusic))) {
        candidates.push_back(std::wstring(myMusic) + L"\\Euro Truck Simulator 2\\music");
        candidates.push_back(std::wstring(myMusic));
    }

    /* 4. Documents\My Music (legacy redirected libraries). */
    if (documents[0] != L'\0') {
        candidates.push_back(std::wstring(documents) + L"\\My Music");
    }

    for (const std::wstring &candidate : candidates) {
        if (DirectoryExists(candidate)) {
            return candidate;
        }
    }

    return std::wstring();
}

/* ------------------------------------------------------------------------- */
/* Audio engine (miniaudio)                                                  */
/* ------------------------------------------------------------------------- */

enum class Action
{
    PlayPause,
    Next,
    Previous,
    SeekForward,
    SeekBackward,
    VolumeUp,
    VolumeDown
};

struct AudioState
{
    std::recursive_mutex mutex;

    ma_engine engine{};
    bool engineReady = false;

    ma_sound sound{};
    bool soundReady = false;

    std::vector<std::string> playlist;
    size_t index = 0;

    bool playing = false;
    float volume = 0.80f;

    std::string musicDirectory;
};

AudioState g_audio;
std::atomic<bool> g_overlayVisible{false};

struct PlayerSnapshot
{
    std::string title;
    std::string status;
    double positionSeconds = 0.0;
    double durationSeconds = 0.0;
    float volume = 0.0f;
    int trackIndex = 0;
    int trackCount = 0;
    bool hasTrack = false;
};

double CursorSeconds(const ma_sound &sound)
{
    ma_uint64 cursor = 0;
    if (ma_sound_get_cursor_in_pcm_frames(&sound, &cursor) != MA_SUCCESS) {
        return 0.0;
    }
    const ma_uint32 sampleRate = ma_engine_get_sample_rate(&g_audio.engine);
    if (sampleRate == 0) {
        return 0.0;
    }
    return static_cast<double>(cursor) / static_cast<double>(sampleRate);
}

double DurationSeconds(const ma_sound &sound)
{
    ma_uint64 length = 0;
    if (ma_sound_get_length_in_pcm_frames(&sound, &length) != MA_SUCCESS) {
        return 0.0;
    }
    const ma_uint32 sampleRate = ma_engine_get_sample_rate(&g_audio.engine);
    if (sampleRate == 0) {
        return 0.0;
    }
    return static_cast<double>(length) / static_cast<double>(sampleRate);
}

/* Caller must hold g_audio.mutex. */
bool LoadTrackLocked(const size_t trackIndex, const bool autoplay)
{
    if (!g_audio.engineReady || g_audio.playlist.empty()) {
        return false;
    }

    const size_t wrapped = trackIndex % g_audio.playlist.size();
    const std::string &path = g_audio.playlist[wrapped];

    if (g_audio.soundReady) {
        ma_sound_stop(&g_audio.sound);
        ma_sound_uninit(&g_audio.sound);
        g_audio.soundReady = false;
    }

    const ma_uint32 flags = MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_NO_PITCH |
                            MA_SOUND_FLAG_NO_SPATIALIZATION;
    const ma_result result = ma_sound_init_from_file(&g_audio.engine, path.c_str(), flags,
                                                     nullptr, nullptr, &g_audio.sound);
    if (result != MA_SUCCESS) {
        LogError("failed to open track '%s' (miniaudio error %d)", FileNameOf(path).c_str(),
                 static_cast<int>(result));
        return false;
    }

    g_audio.soundReady = true;
    g_audio.index = wrapped;
    ma_sound_set_volume(&g_audio.sound, 1.0f);

    if (autoplay) {
        if (ma_sound_start(&g_audio.sound) == MA_SUCCESS) {
            g_audio.playing = true;
        } else {
            g_audio.playing = false;
        }
    } else {
        g_audio.playing = false;
    }

    const double duration = DurationSeconds(g_audio.sound);
    LogInfo("track %u/%u: %s (%.1f s)", static_cast<unsigned>(wrapped + 1),
            static_cast<unsigned>(g_audio.playlist.size()), FileNameOf(path).c_str(), duration);
    return true;
}

bool InitAudio()
{
    std::lock_guard<std::recursive_mutex> lock(g_audio.mutex);

    ma_engine_config config = ma_engine_config_init();
    config.channels = 2;

    const ma_result result = ma_engine_init(&config, &g_audio.engine);
    if (result != MA_SUCCESS) {
        LogError("ma_engine_init failed (error %d); audio playback disabled",
                 static_cast<int>(result));
        return false;
    }

    g_audio.engineReady = true;
    ma_engine_set_volume(&g_audio.engine, g_audio.volume);
    LogInfo("audio engine ready, %u Hz, volume %u%%",
            static_cast<unsigned>(ma_engine_get_sample_rate(&g_audio.engine)),
            static_cast<unsigned>(g_audio.volume * 100.0f + 0.5f));
    return true;
}

void ShutdownAudio()
{
    std::lock_guard<std::recursive_mutex> lock(g_audio.mutex);

    if (g_audio.soundReady) {
        ma_sound_stop(&g_audio.sound);
        ma_sound_uninit(&g_audio.sound);
        g_audio.soundReady = false;
    }
    if (g_audio.engineReady) {
        ma_engine_uninit(&g_audio.engine);
        g_audio.engineReady = false;
    }
    g_audio.playing = false;
    g_audio.playlist.clear();
}

void RescanPlaylist(const bool autoplayFirst)
{
    std::lock_guard<std::recursive_mutex> lock(g_audio.mutex);

    const std::wstring directory = ResolveMusicDirectory();
    std::vector<std::string> found;

    if (directory.empty()) {
        LogWarn("music folder not found (looked for Documents\\%s)", kMusicSubdir);
        g_audio.musicDirectory.clear();
        g_audio.playlist.clear();
        return;
    }

    size_t budget = 2000;
    CollectMusicFiles(directory, 0, found, budget);
    std::sort(found.begin(), found.end(),
              [](const std::string &a, const std::string &b) { return ToLowerAscii(a) < ToLowerAscii(b); });

    g_audio.musicDirectory = WideToUtf8(directory.c_str());
    g_audio.playlist = found;
    g_audio.index = 0;

    LogInfo("music folder: %s", g_audio.musicDirectory.c_str());
    LogInfo("loaded %u track(s)", static_cast<unsigned>(g_audio.playlist.size()));

    if (g_audio.playlist.empty()) {
        LogWarn("no .mp3/.wav/.flac files found; press F8 later after adding music "
                "(the playlist is reloaded on Next/Previous when empty)");
        return;
    }

    if (autoplayFirst) {
        LoadTrackLocked(0, true);
    } else {
        /* Load it paused so the overlay can show the title and duration. */
        LoadTrackLocked(0, false);
    }
}

/* ------------------------------------------------------------------------- */
/* Playback controls (all take the audio lock)                               */
/* ------------------------------------------------------------------------- */

void TogglePlayPause()
{
    std::lock_guard<std::recursive_mutex> lock(g_audio.mutex);
    if (!g_audio.engineReady) {
        return;
    }
    if (g_audio.playlist.empty()) {
        /* Maybe music was added while the game was running. */
        RescanPlaylist(false);
        if (g_audio.playlist.empty()) {
            return;
        }
        LoadTrackLocked(0, true);
        return;
    }
    if (!g_audio.soundReady) {
        LoadTrackLocked(g_audio.index, true);
        return;
    }
    if (g_audio.playing) {
        ma_sound_stop(&g_audio.sound);
        g_audio.playing = false;
        LogInfo("paused");
    } else {
        if (ma_sound_at_end(&g_audio.sound)) {
            ma_sound_seek_to_pcm_frame(&g_audio.sound, 0);
        }
        if (ma_sound_start(&g_audio.sound) == MA_SUCCESS) {
            g_audio.playing = true;
            LogInfo("playing");
        }
    }
}

void ChangeTrack(const int direction)
{
    std::lock_guard<std::recursive_mutex> lock(g_audio.mutex);

    if (g_audio.playlist.empty()) {
        RescanPlaylist(false);
        if (g_audio.playlist.empty()) {
            return;
        }
        LoadTrackLocked(0, true);
        return;
    }

    const size_t count = g_audio.playlist.size();
    const size_t next = (direction < 0) ? ((g_audio.index + count - 1) % count)
                                        : ((g_audio.index + 1) % count);
    LoadTrackLocked(next, true);
}

void SeekRelativeSeconds(const double deltaSeconds)
{
    std::lock_guard<std::recursive_mutex> lock(g_audio.mutex);
    if (!g_audio.soundReady) {
        return;
    }

    ma_uint64 total = 0;
    ma_uint64 cursor = 0;
    if (ma_sound_get_cursor_in_pcm_frames(&g_audio.sound, &cursor) != MA_SUCCESS) {
        return;
    }
    const ma_uint32 sampleRate = ma_engine_get_sample_rate(&g_audio.engine);
    if (sampleRate == 0) {
        return;
    }

    const double step = deltaSeconds * static_cast<double>(sampleRate);
    double target = static_cast<double>(cursor) + step;
    if (target < 0.0) {
        target = 0.0;
    }

    if (ma_sound_get_length_in_pcm_frames(&g_audio.sound, &total) == MA_SUCCESS && total > 0) {
        const double maxFrame = static_cast<double>(total - 1);
        if (target > maxFrame) {
            target = maxFrame;
        }
    }

    ma_sound_seek_to_pcm_frame(&g_audio.sound, static_cast<ma_uint64>(target));

    char stamp[16];
    FormatTime(target / static_cast<double>(sampleRate), stamp, sizeof(stamp));
    LogInfo("seek %+ds -> %s", static_cast<int>(deltaSeconds), stamp);
}

void SeekToFraction(const double fraction)
{
    std::lock_guard<std::recursive_mutex> lock(g_audio.mutex);
    if (!g_audio.soundReady) {
        return;
    }

    ma_uint64 total = 0;
    if (ma_sound_get_length_in_pcm_frames(&g_audio.sound, &total) != MA_SUCCESS || total == 0) {
        return;
    }

    double clamped = fraction;
    if (clamped < 0.0) {
        clamped = 0.0;
    }
    if (clamped > 1.0) {
        clamped = 1.0;
    }

    ma_uint64 target = static_cast<ma_uint64>(clamped * static_cast<double>(total));
    if (target >= total) {
        target = total - 1;
    }
    ma_sound_seek_to_pcm_frame(&g_audio.sound, target);

    const ma_uint32 sampleRate = ma_engine_get_sample_rate(&g_audio.engine);
    if (sampleRate != 0) {
        char stamp[16];
        FormatTime(static_cast<double>(target) / static_cast<double>(sampleRate), stamp,
                   sizeof(stamp));
        LogInfo("scrub -> %s", stamp);
    }
}

void SetVolume(const float volume)
{
    std::lock_guard<std::recursive_mutex> lock(g_audio.mutex);
    float clamped = volume;
    if (clamped < 0.0f) {
        clamped = 0.0f;
    }
    if (clamped > 1.0f) {
        clamped = 1.0f;
    }
    g_audio.volume = clamped;
    if (g_audio.engineReady) {
        ma_engine_set_volume(&g_audio.engine, clamped);
    }
}

void AdjustVolume(const float delta)
{
    std::lock_guard<std::recursive_mutex> lock(g_audio.mutex);
    SetVolume(g_audio.volume + delta);
    LogInfo("volume %u%%", static_cast<unsigned>(g_audio.volume * 100.0f + 0.5f));
}

PlayerSnapshot GetSnapshot()
{
    std::lock_guard<std::recursive_mutex> lock(g_audio.mutex);

    PlayerSnapshot snap;
    snap.volume = g_audio.volume;
    snap.trackCount = static_cast<int>(g_audio.playlist.size());
    snap.trackIndex = g_audio.playlist.empty() ? 0 : static_cast<int>(g_audio.index) + 1;
    snap.hasTrack = g_audio.soundReady;

    if (g_audio.soundReady) {
        snap.positionSeconds = CursorSeconds(g_audio.sound);
        snap.durationSeconds = DurationSeconds(g_audio.sound);
        snap.title = ToDisplayText(StripExtension(FileNameOf(g_audio.playlist[g_audio.index])));
        snap.status = g_audio.playing ? "PLAYING" : "PAUSED";
    } else if (!g_audio.playlist.empty()) {
        snap.title = ToDisplayText(StripExtension(FileNameOf(g_audio.playlist[g_audio.index])));
        snap.status = "STOPPED";
    } else {
        snap.title = "No tracks found";
        snap.status = "IDLE";
    }

    return snap;
}

/* ------------------------------------------------------------------------- */
/* Control thread - serialises player actions off the input hook             */
/* ------------------------------------------------------------------------- */

std::mutex g_actionMutex;
std::vector<Action> g_actionQueue;
HANDLE g_actionEvent = nullptr;
HANDLE g_controlThread = nullptr;
std::atomic<bool> g_threadsRunning{false};

void QueueAction(const Action action)
{
    if (!g_threadsRunning.load()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(g_actionMutex);
        if (g_actionQueue.size() < 64) {
            g_actionQueue.push_back(action);
        }
    }
    if (g_actionEvent != nullptr) {
        SetEvent(g_actionEvent);
    }
}

void ExecuteAction(const Action action)
{
    switch (action) {
        case Action::PlayPause:    TogglePlayPause();          break;
        case Action::Next:         ChangeTrack(1);             break;
        case Action::Previous:     ChangeTrack(-1);            break;
        case Action::SeekForward:  SeekRelativeSeconds(10.0);  break;
        case Action::SeekBackward: SeekRelativeSeconds(-10.0); break;
        case Action::VolumeUp:     AdjustVolume(0.05f);        break;
        case Action::VolumeDown:   AdjustVolume(-0.05f);       break;
    }
}

void CheckTrackFinished()
{
    std::lock_guard<std::recursive_mutex> lock(g_audio.mutex);
    if (!g_audio.soundReady || !g_audio.playing || g_audio.playlist.empty()) {
        return;
    }
    if (ma_sound_at_end(&g_audio.sound)) {
        LogInfo("track finished, advancing");
        const size_t next = (g_audio.index + 1) % g_audio.playlist.size();
        LoadTrackLocked(next, true);
    }
}

DWORD WINAPI ControlThreadProc(LPVOID)
{
    while (g_threadsRunning.load()) {
        WaitForSingleObject(g_actionEvent, 100);

        std::vector<Action> pending;
        {
            std::lock_guard<std::mutex> lock(g_actionMutex);
            pending.swap(g_actionQueue);
        }
        for (const Action action : pending) {
            ExecuteAction(action);
        }

        if (!g_threadsRunning.load()) {
            break;
        }
        CheckTrackFinished();
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Global hotkeys - low level keyboard hook running on its own thread        */
/* ------------------------------------------------------------------------- */

HHOOK g_keyboardHook = nullptr;
DWORD g_hotkeyThreadId = 0;
HANDLE g_hotkeyThread = nullptr;

bool s_keyHeld[256] = {};
bool s_keySwallowed[256] = {};
bool s_ctrlHeld = false;

bool GameIsForeground()
{
    const HWND foreground = GetForegroundWindow();
    if (foreground == nullptr) {
        return false;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(foreground, &pid);
    return pid == GetCurrentProcessId();
}

/*
 * Returns true when the key was consumed by the player.  Only called on a fresh
 * key down, so auto-repeat never retriggers an action.
 */
bool HandleHotkey(const DWORD vkCode)
{
    const bool ctrl = s_ctrlHeld || (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;

    switch (vkCode) {
        case VK_SPACE:
            if (ctrl) { QueueAction(Action::PlayPause); return true; }
            break;
        case VK_RIGHT:
            if (ctrl) { QueueAction(Action::SeekForward); return true; }
            break;
        case VK_LEFT:
            if (ctrl) { QueueAction(Action::SeekBackward); return true; }
            break;
        case VK_UP:
            if (ctrl) { QueueAction(Action::Next); return true; }
            break;
        case VK_DOWN:
            if (ctrl) { QueueAction(Action::Previous); return true; }
            break;
        case VK_PRIOR:
            QueueAction(Action::VolumeUp);
            return true;
        case VK_NEXT:
            QueueAction(Action::VolumeDown);
            return true;
        case VK_F8: {
            const bool visible = !g_overlayVisible.load();
            g_overlayVisible.store(visible);
            LogInfo("overlay %s", visible ? "shown" : "hidden");
            return true;
        }
        default:
            break;
    }
    return false;
}

LRESULT CALLBACK LowLevelKeyboardProc(const int nCode, const WPARAM wParam, const LPARAM lParam)
{
    if (nCode == HC_ACTION) {
        const KBDLLHOOKSTRUCT *info = reinterpret_cast<const KBDLLHOOKSTRUCT *>(lParam);
        const DWORD vk = info->vkCode;
        const bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
        const bool isUp = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);

        if (vk < 256) {
            if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL) {
                if (isDown) {
                    s_ctrlHeld = true;
                } else if (isUp) {
                    s_ctrlHeld = false;
                }
            }

            if (isDown) {
                if (!s_keyHeld[vk]) {
                    s_keyHeld[vk] = true;
                    if (GameIsForeground() && HandleHotkey(vk)) {
                        s_keySwallowed[vk] = true;
                        return 1;
                    }
                } else if (s_keySwallowed[vk]) {
                    return 1;
                }
            } else if (isUp) {
                s_keyHeld[vk] = false;
                if (s_keySwallowed[vk]) {
                    s_keySwallowed[vk] = false;
                    return 1;
                }
            }
        }
    }
    return CallNextHookEx(g_keyboardHook, nCode, wParam, lParam);
}

DWORD WINAPI HotkeyThreadProc(LPVOID)
{
    g_hotkeyThreadId = GetCurrentThreadId();

    g_keyboardHook = SetWindowsHookExA(WH_KEYBOARD_LL, LowLevelKeyboardProc,
                                       GetModuleHandleA(nullptr), 0);
    if (g_keyboardHook == nullptr) {
        LogWarn("SetWindowsHookEx(WH_KEYBOARD_LL) failed (%lu); hotkeys disabled",
                static_cast<unsigned long>(GetLastError()));
    } else {
        LogInfo("global hotkeys installed");
    }

    MSG msg;
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }

    if (g_keyboardHook != nullptr) {
        UnhookWindowsHookEx(g_keyboardHook);
        g_keyboardHook = nullptr;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* D3D9 overlay renderer                                                     */
/* ------------------------------------------------------------------------- */

struct HudVertex
{
    float x;
    float y;
    float z;
    float rhw;
    D3DCOLOR color;
    float u;
    float v;
};

const DWORD kHudFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

constexpr int kAtlasWidth   = 256;
constexpr int kAtlasHeight  = 128;
constexpr int kCellWidth    = 10;
constexpr int kCellHeight   = 16;
constexpr int kAtlasColumns = 16;
constexpr int kFirstGlyph   = 32;
constexpr int kLastGlyph    = 126;
constexpr int kSolidX       = 244; /* centre of the 8x8 white block */
constexpr int kSolidY       = 116;

constexpr float kPanelWidth  = 560.0f;
constexpr float kPanelHeight = 104.0f;
constexpr float kPanelMargin = 24.0f;

struct HudRenderer
{
    IDirect3DDevice9 *device = nullptr;
    IDirect3DTexture9 *fontTexture = nullptr;
    IDirect3DStateBlock9 *stateBlock = nullptr;
    int glyphAdvance[96] = {};
    std::vector<HudVertex> vertices;

    static D3DCOLOR Color(const unsigned alpha, const unsigned r, const unsigned g, const unsigned b)
    {
        return D3DCOLOR_ARGB(alpha, r, g, b);
    }

    void Release()
    {
        if (stateBlock != nullptr) {
            stateBlock->Release();
            stateBlock = nullptr;
        }
        if (fontTexture != nullptr) {
            fontTexture->Release();
            fontTexture = nullptr;
        }
        vertices.clear();
        device = nullptr;
    }

    bool CreateFontTexture()
    {
        BITMAPINFO bitmapInfo;
        ZeroMemory(&bitmapInfo, sizeof(bitmapInfo));
        bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bitmapInfo.bmiHeader.biWidth = kAtlasWidth;
        bitmapInfo.bmiHeader.biHeight = -kAtlasHeight;
        bitmapInfo.bmiHeader.biPlanes = 1;
        bitmapInfo.bmiHeader.biBitCount = 32;
        bitmapInfo.bmiHeader.biCompression = BI_RGB;

        HDC dc = CreateCompatibleDC(nullptr);
        if (dc == nullptr) {
            return false;
        }

        void *bits = nullptr;
        HBITMAP bitmap = CreateDIBSection(dc, &bitmapInfo, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bitmap == nullptr || bits == nullptr) {
            DeleteDC(dc);
            return false;
        }

        HGDIOBJ previous = SelectObject(dc, bitmap);
        memset(bits, 0, static_cast<size_t>(kAtlasWidth) * kAtlasHeight * 4);

        HFONT font = CreateFontA(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                 FIXED_PITCH | FF_MODERN, "Consolas");
        if (font == nullptr) {
            font = CreateFontA(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                               FIXED_PITCH | FF_MODERN, "Courier New");
        }
        if (font == nullptr) {
            font = static_cast<HFONT>(GetStockObject(SYSTEM_FIXED_FONT));
        }

        HGDIOBJ oldFont = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        SetBkColor(dc, RGB(0, 0, 0));

        for (int glyph = kFirstGlyph; glyph <= kLastGlyph; ++glyph) {
            const int slot = glyph - kFirstGlyph;
            const int cellX = (slot % kAtlasColumns) * kCellWidth;
            const int cellY = (slot / kAtlasColumns) * kCellHeight;

            char text[2] = { static_cast<char>(glyph), 0 };
            TextOutA(dc, cellX, cellY, text, 1);

            SIZE extent;
            if (GetTextExtentPoint32A(dc, text, 1, &extent)) {
                glyphAdvance[slot] = extent.cx > 0 ? extent.cx : (kCellWidth / 2);
            } else {
                glyphAdvance[slot] = kCellWidth / 2;
            }
            if (glyphAdvance[slot] > kCellWidth) {
                glyphAdvance[slot] = kCellWidth;
            }
        }

        /* White block used for solid rectangles. */
        {
            const int x0 = kSolidX - 4;
            const int y0 = kSolidY - 4;
            unsigned char *pixels = static_cast<unsigned char *>(bits);
            for (int y = y0; y < y0 + 8; ++y) {
                for (int x = x0; x < x0 + 8; ++x) {
                    unsigned char *pixel = pixels + (static_cast<size_t>(y) * kAtlasWidth + x) * 4;
                    pixel[0] = 255;
                    pixel[1] = 255;
                    pixel[2] = 255;
                    pixel[3] = 255;
                }
            }
        }

        /* GDI gives us coverage in RGB and leaves alpha at zero - rebuild it. */
        {
            unsigned char *pixels = static_cast<unsigned char *>(bits);
            const size_t count = static_cast<size_t>(kAtlasWidth) * kAtlasHeight;
            for (size_t i = 0; i < count; ++i) {
                unsigned char *pixel = pixels + i * 4;
                const unsigned char coverage = pixel[2] > pixel[1] ? pixel[2] : pixel[1];
                pixel[0] = 255;
                pixel[1] = 255;
                pixel[2] = 255;
                pixel[3] = coverage;
            }
        }

        SelectObject(dc, oldFont);
        if (font != nullptr) {
            DeleteObject(font);
        }
        SelectObject(dc, previous);

        if (FAILED(device->CreateTexture(kAtlasWidth, kAtlasHeight, 1, 0, D3DFMT_A8R8G8B8,
                                         D3DPOOL_MANAGED, &fontTexture, nullptr))) {
            fontTexture = nullptr;
            DeleteObject(bitmap);
            DeleteDC(dc);
            return false;
        }

        D3DLOCKED_RECT locked;
        if (FAILED(fontTexture->LockRect(0, &locked, nullptr, 0))) {
            fontTexture->Release();
            fontTexture = nullptr;
            DeleteObject(bitmap);
            DeleteDC(dc);
            return false;
        }
        for (int y = 0; y < kAtlasHeight; ++y) {
            memcpy(static_cast<unsigned char *>(locked.pBits) + static_cast<size_t>(y) * locked.Pitch,
                   static_cast<const unsigned char *>(bits) + static_cast<size_t>(y) * kAtlasWidth * 4,
                   static_cast<size_t>(kAtlasWidth) * 4);
        }
        fontTexture->UnlockRect(0);

        /* `bits` belongs to the DIB section, so it must outlive the upload. */
        DeleteObject(bitmap);
        DeleteDC(dc);

        return true;
    }

    bool EnsureResources(IDirect3DDevice9 *newDevice)
    {
        if (device != newDevice) {
            Release();
            device = newDevice;
        }
        if (fontTexture == nullptr && !CreateFontTexture()) {
            return false;
        }
        if (stateBlock == nullptr) {
            if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &stateBlock))) {
                stateBlock = nullptr;
            }
        }
        return true;
    }

    float MeasureText(const std::string &text) const
    {
        float width = 0.0f;
        for (unsigned char c : text) {
            int glyph = static_cast<int>(c);
            if (glyph < kFirstGlyph || glyph > kLastGlyph) {
                glyph = '?';
            }
            width += static_cast<float>(glyphAdvance[glyph - kFirstGlyph]);
        }
        return width;
    }

    void Rect(const float x, const float y, const float w, const float h, const D3DCOLOR color)
    {
        const float u = static_cast<float>(kSolidX) / kAtlasWidth;
        const float v = static_cast<float>(kSolidY) / kAtlasHeight;

        HudVertex quad[4];
        const float xs[4] = { x, x + w, x + w, x };
        const float ys[4] = { y, y, y + h, y + h };
        for (int i = 0; i < 4; ++i) {
            quad[i].x = xs[i];
            quad[i].y = ys[i];
            quad[i].z = 0.0f;
            quad[i].rhw = 1.0f;
            quad[i].color = color;
            quad[i].u = u;
            quad[i].v = v;
        }

        const int order[6] = { 0, 1, 2, 0, 2, 3 };
        for (int i = 0; i < 6; ++i) {
            vertices.push_back(quad[order[i]]);
        }
    }

    void Text(const float x, const float y, const std::string &text, const D3DCOLOR color)
    {
        float cursorX = x;
        for (unsigned char c : text) {
            int glyph = static_cast<int>(c);
            if (glyph < kFirstGlyph || glyph > kLastGlyph) {
                glyph = '?';
            }
            const int slot = glyph - kFirstGlyph;
            const int advance = glyphAdvance[slot];
            if (advance <= 0) {
                continue;
            }

            const int cellX = (slot % kAtlasColumns) * kCellWidth;
            const int cellY = (slot / kAtlasColumns) * kCellHeight;
            const float u0 = static_cast<float>(cellX) / kAtlasWidth;
            const float v0 = static_cast<float>(cellY) / kAtlasHeight;
            const float u1 = static_cast<float>(cellX + advance) / kAtlasWidth;
            const float v1 = static_cast<float>(cellY + kCellHeight) / kAtlasHeight;

            const float x0 = cursorX;
            const float x1 = cursorX + static_cast<float>(advance);
            const float y0 = y;
            const float y1 = y + static_cast<float>(kCellHeight);

            const HudVertex quad[4] = {
                { x0, y0, 0.0f, 1.0f, color, u0, v0 },
                { x1, y0, 0.0f, 1.0f, color, u1, v0 },
                { x1, y1, 0.0f, 1.0f, color, u1, v1 },
                { x0, y1, 0.0f, 1.0f, color, u0, v1 }
            };
            const int order[6] = { 0, 1, 2, 0, 2, 3 };
            for (int i = 0; i < 6; ++i) {
                vertices.push_back(quad[order[i]]);
            }

            cursorX += static_cast<float>(advance);
        }
    }

    void Flush()
    {
        if (vertices.empty() || device == nullptr || fontTexture == nullptr) {
            vertices.clear();
            return;
        }

        if (stateBlock == nullptr && FAILED(device->CreateStateBlock(D3DSBT_ALL, &stateBlock))) {
            vertices.clear();
            return;
        }
        if (stateBlock != nullptr) {
            stateBlock->Capture();
        }

        device->SetVertexShader(nullptr);
        device->SetPixelShader(nullptr);
        device->SetFVF(kHudFvf);
        device->SetTexture(0, fontTexture);

        device->SetRenderState(D3DRS_ZENABLE, FALSE);
        device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_LIGHTING, FALSE);
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        device->SetRenderState(D3DRS_FOGENABLE, FALSE);
        device->SetRenderState(D3DRS_CLIPPING, FALSE);
        device->SetRenderState(D3DRS_COLORWRITEENABLE,
                               D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                               D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA);

        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);

        device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);

        device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,
                                static_cast<UINT>(vertices.size() / 3),
                                vertices.data(), sizeof(HudVertex));

        if (stateBlock != nullptr) {
            stateBlock->Apply();
        }
        vertices.clear();
    }
};

HudRenderer g_hud;

/* Overlay layout, shared with the window procedure. */
struct HudLayout
{
    float panelX = kPanelMargin;
    float panelY = kPanelMargin;
    float panelW = kPanelWidth;
    float panelH = kPanelHeight;
    float sliderX = kPanelMargin + 14.0f;
    float sliderY = kPanelMargin + 58.0f;
    float sliderW = kPanelWidth - 28.0f;
    float sliderH = 8.0f;
    float mouseScaleX = 1.0f;
    float mouseScaleY = 1.0f;
    bool valid = false;
};

std::mutex g_uiMutex;
HudLayout g_layout;
bool g_mouseOverPanel = false;
bool g_sliderDragging = false;
double g_dragFraction = 0.0;
double g_lastDragSeekTick = 0.0;

double NowSeconds()
{
    static LARGE_INTEGER frequency = { 0, 0 };
    if (frequency.QuadPart == 0) {
        QueryPerformanceFrequency(&frequency);
    }
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return static_cast<double>(counter.QuadPart) / static_cast<double>(frequency.QuadPart);
}

void DrawOverlay(IDirect3DDevice9 *device, const unsigned viewportWidth, const unsigned viewportHeight)
{
    const PlayerSnapshot snap = GetSnapshot();

    HudLayout layout;
    layout.panelW = kPanelWidth;
    layout.panelH = kPanelHeight;
    layout.panelX = kPanelMargin;
    layout.panelY = kPanelMargin;
    if (layout.panelX + layout.panelW > static_cast<float>(viewportWidth) - 8.0f) {
        layout.panelX = 8.0f;
        layout.panelW = static_cast<float>(viewportWidth) - 16.0f;
    }
    if (layout.panelY + layout.panelH > static_cast<float>(viewportHeight) - 8.0f) {
        layout.panelY = 8.0f;
    }
    layout.sliderX = layout.panelX + 14.0f;
    layout.sliderW = layout.panelW - 28.0f;
    layout.sliderY = layout.panelY + 58.0f;
    layout.sliderH = 8.0f;
    layout.valid = true;

    /* Screen <-> backbuffer scaling for the cursor mapping. */
    D3DDEVICE_CREATION_PARAMETERS creation;
    if (SUCCEEDED(device->GetCreationParameters(&creation)) && creation.hFocusWindow != nullptr) {
        RECT clientRect;
        if (GetClientRect(creation.hFocusWindow, &clientRect)) {
            const float clientW = static_cast<float>(clientRect.right - clientRect.left);
            const float clientH = static_cast<float>(clientRect.bottom - clientRect.top);
            if (clientW > 0.0f && clientH > 0.0f) {
                layout.mouseScaleX = static_cast<float>(viewportWidth) / clientW;
                layout.mouseScaleY = static_cast<float>(viewportHeight) / clientH;
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        g_layout = layout;
    }

    bool dragging = false;
    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        dragging = g_sliderDragging;
    }

    const float panelX = layout.panelX;
    const float panelY = layout.panelY;
    const float panelW = layout.panelW;
    const float panelH = layout.panelH;

    /* Panel background: soft drop shadow, body and accent border. */
    g_hud.Rect(panelX + 3.0f, panelY + 4.0f, panelW, panelH, HudRenderer::Color(90, 0, 0, 0));
    g_hud.Rect(panelX, panelY, panelW, panelH, HudRenderer::Color(215, 18, 22, 28));
    g_hud.Rect(panelX, panelY, panelW, 1.0f, HudRenderer::Color(200, 92, 148, 214));
    g_hud.Rect(panelX, panelY + panelH - 1.0f, panelW, 1.0f, HudRenderer::Color(120, 60, 96, 140));
    g_hud.Rect(panelX, panelY, 1.0f, panelH, HudRenderer::Color(120, 60, 96, 140));
    g_hud.Rect(panelX + panelW - 1.0f, panelY, 1.0f, panelH, HudRenderer::Color(120, 60, 96, 140));

    const float textLeft = panelX + 14.0f;
    const float textRight = panelX + panelW - 14.0f;

    /* Row 1: track title + track counter. */
    char counter[32];
    if (snap.trackCount > 0) {
        snprintf(counter, sizeof(counter), "%d/%d", snap.trackIndex, snap.trackCount);
    } else {
        snprintf(counter, sizeof(counter), "--");
    }
    const float counterWidth = g_hud.MeasureText(counter);
    const float titleMaxWidth = (textRight - counterWidth - 12.0f) - textLeft;
    const std::string title = TruncateForWidth(snap.title, titleMaxWidth, 7.2f);
    g_hud.Text(textLeft, panelY + 9.0f, title, HudRenderer::Color(255, 236, 242, 248));
    g_hud.Text(textRight - counterWidth, panelY + 9.0f, counter,
               HudRenderer::Color(210, 150, 176, 204));

    /* Row 2: elapsed / duration + volume. */
    char position[16];
    char duration[16];
    FormatTime(snap.positionSeconds, position, sizeof(position));
    FormatTime(snap.durationSeconds, duration, sizeof(duration));

    char timeText[48];
    snprintf(timeText, sizeof(timeText), "%s / %s", position, duration);
    g_hud.Text(textLeft, panelY + 32.0f, timeText, HudRenderer::Color(235, 160, 188, 214));

    char volumeText[32];
    snprintf(volumeText, sizeof(volumeText), "VOL %u%%",
             static_cast<unsigned>(snap.volume * 100.0f + 0.5f));
    const float volumeWidth = g_hud.MeasureText(volumeText);
    g_hud.Text(textRight - volumeWidth, panelY + 32.0f, volumeText,
               HudRenderer::Color(215, 140, 168, 196));

    /* Status pill next to the time. */
    {
        const D3DCOLOR statusColor = snap.status == "PLAYING"
                                         ? HudRenderer::Color(245, 96, 214, 140)
                                         : HudRenderer::Color(235, 236, 186, 96);
        g_hud.Text(textLeft + g_hud.MeasureText(timeText) + 18.0f, panelY + 32.0f, snap.status,
                   statusColor);
    }

    /* Row 3: scrubbable timeline. */
    double fraction = 0.0;
    if (snap.durationSeconds > 0.5) {
        fraction = snap.positionSeconds / snap.durationSeconds;
    }
    if (fraction < 0.0) {
        fraction = 0.0;
    }
    if (fraction > 1.0) {
        fraction = 1.0;
    }

    const float sliderX = layout.sliderX;
    const float sliderY = layout.sliderY;
    const float sliderW = layout.sliderW;
    const float sliderH = layout.sliderH;

    bool hovered = dragging;
    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        hovered = hovered || g_mouseOverPanel;
    }

    g_hud.Rect(sliderX, sliderY, sliderW, sliderH, HudRenderer::Color(255, 44, 50, 60));
    if (fraction > 0.0) {
        g_hud.Rect(sliderX, sliderY, sliderW * static_cast<float>(fraction), sliderH,
                   dragging ? HudRenderer::Color(255, 130, 200, 255)
                            : HudRenderer::Color(255, 92, 168, 232));
    }
    if (snap.durationSeconds > 0.5) {
        const float knobX = sliderX + sliderW * static_cast<float>(fraction);
        const float knobW = hovered ? 4.0f : 3.0f;
        g_hud.Rect(knobX - knobW * 0.5f, sliderY - 4.0f, knobW, sliderH + 8.0f,
                   HudRenderer::Color(255, 236, 244, 252));
    }

    /* Row 4: key hints. */
    g_hud.Text(textLeft, panelY + 76.0f,
               "Ctrl+Space play | Ctrl+Left/Right seek | Ctrl+Up/Down track | F8 hide",
               HudRenderer::Color(190, 138, 154, 172));

    g_hud.Flush();
}

/* ------------------------------------------------------------------------- */
/* D3D9 hooking (vtable patch, no external hooking library needed)           */
/* ------------------------------------------------------------------------- */

typedef HRESULT (WINAPI *EndSceneFn)(IDirect3DDevice9 *);
typedef HRESULT (WINAPI *ResetFn)(IDirect3DDevice9 *, D3DPRESENT_PARAMETERS *);
typedef HRESULT (WINAPI *CreateDeviceFn)(IDirect3D9 *, UINT, D3DDEVTYPE, HWND, DWORD,
                                         D3DPRESENT_PARAMETERS *, IDirect3DDevice9 **);
typedef IDirect3D9 *(WINAPI *Direct3DCreate9Fn)(UINT);
typedef HRESULT (WINAPI *Direct3DCreate9ExFn)(UINT, IDirect3D9Ex **);

constexpr int kEndSceneVtableIndex = 42;
constexpr int kResetVtableIndex = 16;
constexpr int kCreateDeviceVtableIndex = 16;    /* IDirect3D9 */

EndSceneFn g_originalEndScene = nullptr;
ResetFn g_originalReset = nullptr;
CreateDeviceFn g_realCreateDevice = nullptr;
Direct3DCreate9Fn g_realDirect3DCreate9 = nullptr;
Direct3DCreate9ExFn g_realDirect3DCreate9Ex = nullptr;
bool g_d3dHooked = false;

HWND g_gameWindow = nullptr;
WNDPROC g_originalWndProc = nullptr;
volatile LONG g_installingWndProc = 0;

std::mutex g_renderMutex;

bool OverlayPointInsidePanel(const POINT &clientPoint, const HudLayout &layout)
{
    const float x = static_cast<float>(clientPoint.x) * layout.mouseScaleX;
    const float y = static_cast<float>(clientPoint.y) * layout.mouseScaleY;
    return x >= layout.panelX && x <= layout.panelX + layout.panelW &&
           y >= layout.panelY && y <= layout.panelY + layout.panelH;
}

bool OverlayPointInsideSlider(const POINT &clientPoint, const HudLayout &layout)
{
    const float x = static_cast<float>(clientPoint.x) * layout.mouseScaleX;
    const float y = static_cast<float>(clientPoint.y) * layout.mouseScaleY;
    return x >= layout.sliderX && x <= layout.sliderX + layout.sliderW &&
           y >= layout.sliderY - 10.0f && y <= layout.sliderY + layout.sliderH + 10.0f;
}

void OverlaySeekFromPoint(const POINT &clientPoint, const bool force)
{
    HudLayout layout;
    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        if (!g_layout.valid) {
            return;
        }
        layout = g_layout;
    }

    const float x = static_cast<float>(clientPoint.x) * layout.mouseScaleX;
    double fraction = 0.0;
    if (layout.sliderW > 0.0f) {
        fraction = (x - layout.sliderX) / layout.sliderW;
    }
    if (fraction < 0.0) {
        fraction = 0.0;
    }
    if (fraction > 1.0) {
        fraction = 1.0;
    }

    /* Throttle the decoder restarts while dragging. */
    const double now = NowSeconds();
    if (!force && (now - g_lastDragSeekTick) < 0.08) {
        return;
    }
    g_lastDragSeekTick = now;

    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        g_dragFraction = fraction;
    }
    SeekToFraction(fraction);
}

void OverlayUpdateMouse(const POINT &clientPoint)
{
    HudLayout layout;
    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        if (!g_layout.valid) {
            return;
        }
        layout = g_layout;
    }
    const bool inside = OverlayPointInsidePanel(clientPoint, layout);
    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        g_mouseOverPanel = inside;
    }
}

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (g_overlayVisible.load() && !g_shuttingDown.load()) {
        switch (message) {
            case WM_MOUSEMOVE: {
                POINT point;
                point.x = static_cast<LONG>(static_cast<short>(LOWORD(lParam)));
                point.y = static_cast<LONG>(static_cast<short>(HIWORD(lParam)));
                OverlayUpdateMouse(point);
                if (g_sliderDragging) {
                    OverlaySeekFromPoint(point, false);
                    return 0;
                }
                break;
            }
            case WM_LBUTTONDOWN: {
                POINT point;
                point.x = static_cast<LONG>(static_cast<short>(LOWORD(lParam)));
                point.y = static_cast<LONG>(static_cast<short>(HIWORD(lParam)));

                HudLayout layout;
                {
                    std::lock_guard<std::mutex> lock(g_uiMutex);
                    layout = g_layout;
                }
                if (layout.valid && OverlayPointInsideSlider(point, layout)) {
                    g_sliderDragging = true;
                    SetCapture(hwnd);
                    OverlaySeekFromPoint(point, true);
                    return 0;
                }
                if (layout.valid && OverlayPointInsidePanel(point, layout)) {
                    OverlayUpdateMouse(point);
                    return 0;
                }
                break;
            }
            case WM_LBUTTONUP: {
                if (g_sliderDragging) {
                    POINT point;
                    point.x = static_cast<LONG>(static_cast<short>(LOWORD(lParam)));
                    point.y = static_cast<LONG>(static_cast<short>(HIWORD(lParam)));
                    OverlaySeekFromPoint(point, true);
                    g_sliderDragging = false;
                    ReleaseCapture();
                    return 0;
                }
                break;
            }
            case WM_MOUSEWHEEL: {
                /* WM_MOUSEWHEEL reports screen coordinates, not client ones. */
                POINT point;
                point.x = static_cast<LONG>(static_cast<short>(LOWORD(lParam)));
                point.y = static_cast<LONG>(static_cast<short>(HIWORD(lParam)));
                ScreenToClient(hwnd, &point);

                HudLayout layout;
                {
                    std::lock_guard<std::mutex> lock(g_uiMutex);
                    layout = g_layout;
                }
                if (layout.valid && OverlayPointInsidePanel(point, layout)) {
                    const short delta = static_cast<short>(HIWORD(wParam));
                    QueueAction(delta > 0 ? Action::VolumeUp : Action::VolumeDown);
                    return 0;
                }
                break;
            }
            case WM_SETCURSOR: {
                if (LOWORD(lParam) == HTCLIENT && g_mouseOverPanel) {
                    SetCursor(LoadCursorA(nullptr, IDC_ARROW));
                    return TRUE;
                }
                break;
            }
            default:
                break;
        }
    }

    if (g_originalWndProc != nullptr) {
        return CallWindowProcA(g_originalWndProc, hwnd, message, wParam, lParam);
    }
    return DefWindowProcA(hwnd, message, wParam, lParam);
}

/* Installs the WndProc hook the first time we see the game window. */
void EnsureWindowSubclassed(IDirect3DDevice9 *device)
{
    if (g_gameWindow != nullptr) {
        return;
    }
    if (InterlockedCompareExchange(&g_installingWndProc, 1, 0) != 0) {
        return;
    }

    D3DDEVICE_CREATION_PARAMETERS creation;
    if (SUCCEEDED(device->GetCreationParameters(&creation)) && creation.hFocusWindow != nullptr) {
        WNDPROC previous = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrA(creation.hFocusWindow, GWLP_WNDPROC,
                              reinterpret_cast<LONG_PTR>(OverlayWndProc)));
        if (previous != nullptr) {
            g_originalWndProc = previous;
            g_gameWindow = creation.hFocusWindow;
            LogInfo("game window 0x%08lX subclassed for overlay input",
                    static_cast<unsigned long>(reinterpret_cast<ULONG_PTR>(creation.hFocusWindow)));
        }
    }

    InterlockedExchange(&g_installingWndProc, 0);
}

void RemoveWindowSubclass()
{
    if (g_gameWindow != nullptr && g_originalWndProc != nullptr) {
        SetWindowLongPtrA(g_gameWindow, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(g_originalWndProc));
        g_originalWndProc = nullptr;
        g_gameWindow = nullptr;
    }
}

void RenderOverlay(IDirect3DDevice9 *device)
{
    static bool s_firstFrameLogged = false;
    static bool s_failureLogged = false;

    std::lock_guard<std::mutex> lock(g_renderMutex);

    if (!g_overlayVisible.load() || g_shuttingDown.load() || device == nullptr) {
        return;
    }
    if (device->TestCooperativeLevel() != D3D_OK) {
        if (!s_failureLogged) {
            s_failureLogged = true;
            LogWarn("overlay: D3D device not ready");
        }
        return;
    }

    D3DVIEWPORT9 viewport;
    if (FAILED(device->GetViewport(&viewport))) {
        if (!s_failureLogged) {
            s_failureLogged = true;
            LogWarn("overlay: GetViewport failed");
        }
        return;
    }
    if (viewport.Width < 320 || viewport.Height < 200) {
        return;
    }

    if (!g_hud.EnsureResources(device)) {
        if (!s_failureLogged) {
            s_failureLogged = true;
            LogWarn("overlay: font texture / state block creation failed");
        }
        return;
    }

    if (!s_firstFrameLogged) {
        s_firstFrameLogged = true;
        LogInfo("overlay: rendering at %ux%u", static_cast<unsigned>(viewport.Width),
                static_cast<unsigned>(viewport.Height));
    }

    EnsureWindowSubclassed(device);
    DrawOverlay(device, viewport.Width, viewport.Height);
}

HRESULT WINAPI HookedEndScene(IDirect3DDevice9 *device)
{
    static bool s_hookLogged = false;
    if (!s_hookLogged) {
        s_hookLogged = true;
        LogInfo("EndScene hook reached");
    }
    if (!g_shuttingDown.load()) {
        RenderOverlay(device);
    }
    return g_originalEndScene(device);
}

HRESULT WINAPI HookedReset(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *presentParams)
{
    {
        std::lock_guard<std::mutex> lock(g_renderMutex);
        g_hud.Release();
    }
    const HRESULT result = g_originalReset(device, presentParams);
    if (SUCCEEDED(result)) {
        std::lock_guard<std::mutex> lock(g_renderMutex);
        g_hud.EnsureResources(device);
    }
    return result;
}

/*
 * A D3D9 vtable is not necessarily shared between devices: some runtimes hand
 * every device its own vtable clone, so patching a dummy device's vtable has no
 * effect on the game's device.  The reliable route is to intercept
 * Direct3DCreate9 in the game's import table, patch IDirect3D9::CreateDevice on
 * the object it returns, and patch the vtable of the device the game actually
 * creates.  The dummy-device patch is kept as a cheap fallback for the common
 * case where all devices do share one vtable (and for devices that already
 * existed before the plugin was loaded).
 */

struct PatchedSlot
{
    void **slot;
    void *replacement;
    void *original;
};

std::mutex g_patchMutex;
std::vector<PatchedSlot> g_patchedSlots;

bool PatchSlotOnce(void **slot, void *replacement)
{
    if (slot == nullptr || *slot == replacement) {
        return false;
    }

    DWORD oldProtect = 0;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_EXECUTE_READWRITE, &oldProtect)) {
        return false;
    }
    void *original = *slot;
    *slot = replacement;
    DWORD ignored = 0;
    VirtualProtect(slot, sizeof(void *), oldProtect, &ignored);

    {
        std::lock_guard<std::mutex> lock(g_patchMutex);
        g_patchedSlots.push_back({ slot, replacement, original });
    }
    return true;
}

void RestorePatchedSlots()
{
    std::lock_guard<std::mutex> lock(g_patchMutex);
    for (const PatchedSlot &patched : g_patchedSlots) {
        if (patched.slot == nullptr || *patched.slot != patched.replacement) {
            continue;
        }
        DWORD oldProtect = 0;
        if (VirtualProtect(patched.slot, sizeof(void *), PAGE_EXECUTE_READWRITE, &oldProtect)) {
            *patched.slot = patched.original;
            DWORD ignored = 0;
            VirtualProtect(patched.slot, sizeof(void *), oldProtect, &ignored);
        }
    }
    g_patchedSlots.clear();
}

bool PatchDeviceVtableSlots(void **vtable)
{
    if (vtable == nullptr) {
        return false;
    }

    bool patched = false;
    if (vtable[kEndSceneVtableIndex] != reinterpret_cast<void *>(&HookedEndScene)) {
        g_originalEndScene = reinterpret_cast<EndSceneFn>(vtable[kEndSceneVtableIndex]);
        patched = PatchSlotOnce(&vtable[kEndSceneVtableIndex],
                                reinterpret_cast<void *>(&HookedEndScene)) || patched;
    }
    if (vtable[kResetVtableIndex] != reinterpret_cast<void *>(&HookedReset)) {
        g_originalReset = reinterpret_cast<ResetFn>(vtable[kResetVtableIndex]);
        patched = PatchSlotOnce(&vtable[kResetVtableIndex],
                                reinterpret_cast<void *>(&HookedReset)) || patched;
    }
    return patched;
}

void PatchDeviceVtable(IDirect3DDevice9 *device)
{
    if (device == nullptr) {
        return;
    }
    PatchDeviceVtableSlots(*reinterpret_cast<void ***>(device));
}

/* Walks the import directory of `module` and redirects one imported function. */
bool HookIatEntry(HMODULE module, const char *importedModule, const char *functionName,
                  void *replacement, void **original)
{
    if (module == nullptr || importedModule == nullptr || functionName == nullptr) {
        return false;
    }

    unsigned char *base = reinterpret_cast<unsigned char *>(module);
    const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        return false;
    }
    const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) {
        return false;
    }

    const IMAGE_DATA_DIRECTORY &directory =
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (directory.VirtualAddress == 0 || directory.Size == 0) {
        return false;
    }

    IMAGE_IMPORT_DESCRIPTOR *descriptor =
        reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + directory.VirtualAddress);

    for (; descriptor->Name != 0; ++descriptor) {
        const char *dllName = reinterpret_cast<const char *>(base + descriptor->Name);
        if (_stricmp(dllName, importedModule) != 0) {
            continue;
        }
        if (descriptor->OriginalFirstThunk == 0) {
            continue;
        }

        IMAGE_THUNK_DATA *nameThunk = reinterpret_cast<IMAGE_THUNK_DATA *>(
            base + descriptor->OriginalFirstThunk);
        IMAGE_THUNK_DATA *addressThunk =
            reinterpret_cast<IMAGE_THUNK_DATA *>(base + descriptor->FirstThunk);

        for (; nameThunk->u1.AddressOfData != 0; ++nameThunk, ++addressThunk) {
            if (nameThunk->u1.Ordinal & IMAGE_ORDINAL_FLAG) {
                continue;
            }
            const IMAGE_IMPORT_BY_NAME *imported = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(
                base + nameThunk->u1.AddressOfData);
            if (strcmp(reinterpret_cast<const char *>(imported->Name), functionName) != 0) {
                continue;
            }

            void **slot = reinterpret_cast<void **>(&addressThunk->u1.Function);
            if (original != nullptr) {
                *original = *slot;
            }
            return PatchSlotOnce(slot, replacement);
        }
    }
    return false;
}

HRESULT WINAPI HookedCreateDevice(IDirect3D9 *self, UINT adapter, D3DDEVTYPE deviceType,
                                  HWND focusWindow, DWORD behaviorFlags,
                                  D3DPRESENT_PARAMETERS *presentParams,
                                  IDirect3DDevice9 **device)
{
    if (g_realCreateDevice == nullptr) {
        return D3DERR_INVALIDCALL;
    }

    const HRESULT result = g_realCreateDevice(self, adapter, deviceType, focusWindow,
                                              behaviorFlags, presentParams, device);
    if (SUCCEEDED(result) && device != nullptr && *device != nullptr) {
        PatchDeviceVtable(*device);
        LogInfo("game D3D9 device hooked (EndScene vtable[%d], Reset vtable[%d])",
                kEndSceneVtableIndex, kResetVtableIndex);
    }
    return result;
}

IDirect3D9 *WINAPI HookedDirect3DCreate9(UINT sdkVersion)
{
    if (g_realDirect3DCreate9 == nullptr) {
        return nullptr;
    }

    IDirect3D9 *d3d = g_realDirect3DCreate9(sdkVersion);
    if (d3d != nullptr) {
        void **vtable = *reinterpret_cast<void ***>(d3d);
        if (vtable != nullptr &&
            vtable[kCreateDeviceVtableIndex] != reinterpret_cast<void *>(&HookedCreateDevice)) {
            g_realCreateDevice =
                reinterpret_cast<CreateDeviceFn>(vtable[kCreateDeviceVtableIndex]);
            PatchSlotOnce(&vtable[kCreateDeviceVtableIndex],
                          reinterpret_cast<void *>(&HookedCreateDevice));
            LogInfo("IDirect3D9::CreateDevice intercepted");
        }
    }
    return d3d;
}

HRESULT WINAPI HookedDirect3DCreate9Ex(UINT sdkVersion, IDirect3D9Ex **d3dEx)
{
    if (g_realDirect3DCreate9Ex == nullptr) {
        return E_FAIL;
    }

    const HRESULT result = g_realDirect3DCreate9Ex(sdkVersion, d3dEx);
    if (SUCCEEDED(result) && d3dEx != nullptr && *d3dEx != nullptr) {
        void **vtable = *reinterpret_cast<void ***>(*d3dEx);
        if (vtable != nullptr &&
            vtable[kCreateDeviceVtableIndex] != reinterpret_cast<void *>(&HookedCreateDevice)) {
            g_realCreateDevice =
                reinterpret_cast<CreateDeviceFn>(vtable[kCreateDeviceVtableIndex]);
            PatchSlotOnce(&vtable[kCreateDeviceVtableIndex],
                          reinterpret_cast<void *>(&HookedCreateDevice));
            LogInfo("IDirect3D9Ex::CreateDevice intercepted");
        }
    }
    return result;
}

bool PatchDummyDeviceVtable()
{
    const HINSTANCE instance = GetModuleHandleA(nullptr);
    const char *const classBase = "ETS2RadioModDummyWindow";

    WNDCLASSEXA windowClass;
    ZeroMemory(&windowClass, sizeof(windowClass));
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = DefWindowProcA;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = classBase;

    if (RegisterClassExA(&windowClass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        LogWarn("could not register dummy window class (%lu)",
                static_cast<unsigned long>(GetLastError()));
        return false;
    }

    HWND dummyWindow = CreateWindowExA(0, classBase, "ets2_radio_mod", WS_POPUP, 0, 0, 4, 4,
                                       nullptr, nullptr, instance, nullptr);
    if (dummyWindow == nullptr) {
        UnregisterClassA(classBase, instance);
        return false;
    }

    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (d3d == nullptr) {
        DestroyWindow(dummyWindow);
        UnregisterClassA(classBase, instance);
        return false;
    }

    D3DPRESENT_PARAMETERS presentParams;
    ZeroMemory(&presentParams, sizeof(presentParams));
    presentParams.Windowed = TRUE;
    presentParams.SwapEffect = D3DSWAPEFFECT_DISCARD;
    presentParams.BackBufferFormat = D3DFMT_UNKNOWN;
    presentParams.BackBufferWidth = 4;
    presentParams.BackBufferHeight = 4;
    presentParams.hDeviceWindow = dummyWindow;

    IDirect3DDevice9 *dummyDevice = nullptr;
    HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, dummyWindow,
                                   D3DCREATE_SOFTWARE_VERTEXPROCESSING, &presentParams,
                                   &dummyDevice);
    if (FAILED(hr)) {
        hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_NULLREF, dummyWindow,
                               D3DCREATE_SOFTWARE_VERTEXPROCESSING, &presentParams,
                               &dummyDevice);
    }

    bool patched = false;
    if (SUCCEEDED(hr) && dummyDevice != nullptr) {
        patched = PatchDeviceVtableSlots(*reinterpret_cast<void ***>(dummyDevice));
        dummyDevice->Release();
    }

    /* Keep the IDirect3D9 reference so d3d9.dll cannot be unloaded under us. */
    DestroyWindow(dummyWindow);
    return patched;
}

bool InstallD3DHooks()
{
    if (g_d3dHooked) {
        return true;
    }

    bool installed = false;

    /* 1. Intercept device creation in the game's import table. */
    void *originalCreate9 = nullptr;
    if (HookIatEntry(GetModuleHandleA(nullptr), "d3d9.dll", "Direct3DCreate9",
                     reinterpret_cast<void *>(&HookedDirect3DCreate9), &originalCreate9)) {
        g_realDirect3DCreate9 = reinterpret_cast<Direct3DCreate9Fn>(originalCreate9);
        installed = true;
        LogInfo("Direct3DCreate9 intercepted via the game's import table");
    } else {
        void *originalCreate9Ex = nullptr;
        if (HookIatEntry(GetModuleHandleA(nullptr), "d3d9.dll", "Direct3DCreate9Ex",
                         reinterpret_cast<void *>(&HookedDirect3DCreate9Ex), &originalCreate9Ex)) {
            g_realDirect3DCreate9Ex = reinterpret_cast<Direct3DCreate9ExFn>(originalCreate9Ex);
            installed = true;
            LogInfo("Direct3DCreate9Ex intercepted via the game's import table");
        }
    }

    /* 2. Fallback for already existing devices / shared vtables. */
    if (PatchDummyDeviceVtable()) {
        installed = true;
    }

    g_d3dHooked = installed;
    if (!installed) {
        LogWarn("could not install any D3D9 hook; overlay unavailable");
    }
    return installed;
}

void RemoveD3DHooks()
{
    if (!g_d3dHooked) {
        return;
    }

    RestorePatchedSlots();

    g_d3dHooked = false;
    g_originalEndScene = nullptr;
    g_originalReset = nullptr;
    g_realCreateDevice = nullptr;
    g_realDirect3DCreate9 = nullptr;
    g_realDirect3DCreate9Ex = nullptr;
}

/* ------------------------------------------------------------------------- */
/* Thread lifecycle                                                          */
/* ------------------------------------------------------------------------- */

void StartThreads()
{
    g_threadsRunning.store(true);

    g_actionEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    if (g_actionEvent == nullptr) {
        LogWarn("could not create action event (%lu)", static_cast<unsigned long>(GetLastError()));
    }

    g_controlThread = CreateThread(nullptr, 0, ControlThreadProc, nullptr, 0, nullptr);
    if (g_controlThread != nullptr) {
        SetThreadPriority(g_controlThread, THREAD_PRIORITY_BELOW_NORMAL);
    } else {
        LogWarn("could not start control thread (%lu)", static_cast<unsigned long>(GetLastError()));
    }

    g_hotkeyThread = CreateThread(nullptr, 0, HotkeyThreadProc, nullptr, 0, nullptr);
    if (g_hotkeyThread == nullptr) {
        LogWarn("could not start hotkey thread (%lu)", static_cast<unsigned long>(GetLastError()));
    }

    /* Give the hook thread a moment to install the keyboard hook. */
    for (int i = 0; i < 100 && g_hotkeyThreadId == 0; ++i) {
        Sleep(1);
    }
}

void StopThreads()
{
    g_threadsRunning.store(false);

    if (g_actionEvent != nullptr) {
        SetEvent(g_actionEvent);
    }

    if (g_hotkeyThreadId != 0) {
        PostThreadMessageA(g_hotkeyThreadId, WM_QUIT, 0, 0);
    }

    if (g_controlThread != nullptr) {
        WaitForSingleObject(g_controlThread, 3000);
        CloseHandle(g_controlThread);
        g_controlThread = nullptr;
    }
    if (g_hotkeyThread != nullptr) {
        WaitForSingleObject(g_hotkeyThread, 3000);
        CloseHandle(g_hotkeyThread);
        g_hotkeyThread = nullptr;
    }
    if (g_actionEvent != nullptr) {
        CloseHandle(g_actionEvent);
        g_actionEvent = nullptr;
    }

    g_hotkeyThreadId = 0;
}

} /* namespace */

/* ------------------------------------------------------------------------- */
/* DLL entry points                                                          */
/* ------------------------------------------------------------------------- */

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}

extern "C" __declspec(dllexport) SCSAPI_RESULT scs_telemetry_init(
    const scs_u32_t version, const scs_telemetry_init_params_t *const params)
{
    if (params == nullptr) {
        return SCS_RESULT_invalid_parameter;
    }

    g_log = params->log;

    if (version != SCS_TELEMETRY_VERSION_1_00) {
        LogWarn("unsupported telemetry version %u (expected %u)", static_cast<unsigned>(version),
                static_cast<unsigned>(SCS_TELEMETRY_VERSION_1_00));
        return SCS_RESULT_unsupported;
    }

    bool expected = false;
    if (!g_initialized.compare_exchange_strong(expected, true)) {
        LogWarn("scs_telemetry_init called twice; ignoring");
        return SCS_RESULT_already_registered;
    }

    g_shuttingDown.store(false);

    LogInfo("ets2_radio_mod starting (telemetry version %u)", static_cast<unsigned>(version));
    if (params->game_name != nullptr) {
        LogInfo("game: %s", params->game_name);
    }
    if (params->game_version != nullptr) {
        LogInfo("game version: %s", params->game_version);
    }

    const bool audioReady = InitAudio();
    RescanPlaylist(false);
    if (!audioReady) {
        LogWarn("audio engine unavailable - only the overlay and hotkeys will work");
    }

    StartThreads();

    if (!InstallD3DHooks()) {
        LogWarn("DX9 overlay unavailable - audio controls keep working");
    }

    LogInfo("ready - F8 toggles the mini player, Ctrl+Space play/pause");

    return SCS_RESULT_ok;
}

extern "C" __declspec(dllexport) SCSAPI_VOID scs_telemetry_shutdown(void)
{
    if (!g_initialized.load()) {
        return;
    }
    g_initialized.store(false);
    g_shuttingDown.store(true);

    StopThreads();
    RemoveWindowSubclass();
    RemoveD3DHooks();

    {
        std::lock_guard<std::mutex> lock(g_renderMutex);
        g_hud.Release();
    }

    ShutdownAudio();

    LogInfo("ets2_radio_mod stopped");
    g_log = nullptr;
}
