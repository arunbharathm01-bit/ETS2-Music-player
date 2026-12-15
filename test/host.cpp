/*
 * host.cpp - offline test harness for ets2_radio_mod.dll
 *
 * This is NOT part of the shipped mod.  It is a small 32 bit Windows program
 * that pretends to be ETS2: it loads the plugin, calls scs_telemetry_init with
 * a fake SDK v1.0 parameter block, injects the hotkeys, drives a D3D9 device so
 * the EndScene overlay really renders, clicks the timeline and then shuts the
 * plugin down again.  Everything the plugin logs is written to
 *   %TEMP%\ets2_radio_mod_test\plugin.log
 * and checked at the end.
 *
 * Build:
 *   i686-w64-mingw32-g++ -municode? (no) -std=c++17 -O2 -Iinclude test/host.cpp \
 *       -o build/host.exe -ld3d9 -luser32 -lgdi32 -lole32 -lwinmm -static
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <d3d9.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "scssdk.h"
#include "scssdk_value.h"
#include "scssdk_telemetry.h"

namespace {

HWND g_window = nullptr;
IDirect3DDevice9 *g_device = nullptr;
FILE *g_logFile = nullptr;
bool g_pluginReady = false;
volatile LONG g_sequenceDone = 0;
volatile LONG g_overlayPixels = 0;
volatile LONG g_markerVisible = 0;

const D3DCOLOR kClearColor = D3DCOLOR_XRGB(6, 8, 14);

std::string TempDirectory()
{
    char buffer[MAX_PATH];
    const DWORD length = GetTempPathA(MAX_PATH, buffer);
    std::string path(buffer, length);
    if (!path.empty() && (path.back() == '\\' || path.back() == '/')) {
        path.pop_back();
    }
    return path + "\\ets2_radio_mod_test";
}

void EnsureDirectory(const std::string &path)
{
    CreateDirectoryA(path.c_str(), nullptr);
}

/* Writes a 30 second stereo sine wave so the plugin has something to play. */
bool WriteTestWav(const std::string &path, const double seconds)
{
    const int sampleRate = 44100;
    const int channels = 2;
    const int bitsPerSample = 16;
    const unsigned totalFrames = static_cast<unsigned>(sampleRate * seconds);
    const unsigned dataBytes = totalFrames * channels * (bitsPerSample / 8);

    FILE *file = fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return false;
    }

    const unsigned byteRate = sampleRate * channels * (bitsPerSample / 8);
    const unsigned short blockAlign = static_cast<unsigned short>(channels * (bitsPerSample / 8));
    const unsigned short audioFormat = 1;
    const unsigned short channelCount = static_cast<unsigned short>(channels);
    const unsigned sampleRateValue = static_cast<unsigned>(sampleRate);
    const unsigned short bits = static_cast<unsigned short>(bitsPerSample);
    const unsigned riffSize = 36 + dataBytes;
    const unsigned subChunkSize = dataBytes;
    const unsigned fmtSize = 16;

    fwrite("RIFF", 1, 4, file);
    fwrite(&riffSize, 4, 1, file);
    fwrite("WAVE", 1, 4, file);
    fwrite("fmt ", 1, 4, file);
    fwrite(&fmtSize, 4, 1, file);
    fwrite(&audioFormat, 2, 1, file);
    fwrite(&channelCount, 2, 1, file);
    fwrite(&sampleRateValue, 4, 1, file);
    fwrite(&byteRate, 4, 1, file);
    fwrite(&blockAlign, 2, 1, file);
    fwrite(&bits, 2, 1, file);
    fwrite("data", 1, 4, file);
    fwrite(&subChunkSize, 4, 1, file);

    for (unsigned frame = 0; frame < totalFrames; ++frame) {
        const double t = static_cast<double>(frame) / sampleRate;
        const short sample = static_cast<short>(8000.0 * sin(2.0 * 3.14159265358979 * 220.0 * t));
        for (int channel = 0; channel < channels; ++channel) {
            fwrite(&sample, 2, 1, file);
        }
    }

    fclose(file);
    return true;
}

/* ------------------------------------------------------------------------- */
/* Log capture                                                               */
/* ------------------------------------------------------------------------- */

void SCSAPI_CALL CaptureLog(const scs_log_type_t type, const scs_string_t message)
{
    const char *kind = "INFO";
    if (type == SCS_LOG_TYPE_warning) {
        kind = "WARN";
    } else if (type == SCS_LOG_TYPE_error) {
        kind = "ERR ";
    }

    printf("[plugin %s] %s\n", kind, message);
    fflush(stdout);
    if (g_logFile != nullptr) {
        fprintf(g_logFile, "[%s] %s\n", kind, message);
        fflush(g_logFile);
    }
}

scs_result_t SCSAPI_CALL StubRegister(const scs_string_t, const scs_u32_t, const scs_u32_t,
                                      const scs_telemetry_callback_t, const scs_context_t)
{
    return SCS_RESULT_ok;
}

void SCSAPI_CALL StubUnregister(const scs_string_t, const scs_u32_t) {}

/* ------------------------------------------------------------------------- */
/* Input injection                                                           */
/* ------------------------------------------------------------------------- */

void KeyEvent(const WORD vk, const bool down)
{
    INPUT input;
    ZeroMemory(&input, sizeof(input));
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    SendInput(1, &input, sizeof(input));
    Sleep(25);
}

void PressChord(const WORD modifier, const WORD key)
{
    if (modifier != 0) {
        KeyEvent(modifier, true);
    }
    KeyEvent(key, true);
    KeyEvent(key, false);
    if (modifier != 0) {
        KeyEvent(modifier, false);
    }
}

/* ------------------------------------------------------------------------- */
/* D3D9 device                                                               */
/* ------------------------------------------------------------------------- */

bool CreateDevice()
{
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (d3d == nullptr) {
        return false;
    }

    D3DPRESENT_PARAMETERS present;
    ZeroMemory(&present, sizeof(present));
    present.Windowed = TRUE;
    present.SwapEffect = D3DSWAPEFFECT_DISCARD;
    present.BackBufferFormat = D3DFMT_X8R8G8B8;
    present.BackBufferWidth = 800;
    present.BackBufferHeight = 600;
    present.BackBufferCount = 1;
    present.hDeviceWindow = g_window;
    present.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    present.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;

    const HRESULT result = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, g_window,
                                             D3DCREATE_SOFTWARE_VERTEXPROCESSING, &present,
                                             &g_device);
    d3d->Release();
    return SUCCEEDED(result) && g_device != nullptr;
}

int CountOverlayPixels()
{
    if (g_device == nullptr) {
        return 0;
    }

    IDirect3DSurface9 *backBuffer = nullptr;
    if (FAILED(g_device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer))) {
        return 0;
    }

    D3DLOCKED_RECT locked;
    if (FAILED(backBuffer->LockRect(&locked, nullptr, D3DLOCK_READONLY))) {
        backBuffer->Release();
        return 0;
    }

    int painted = 0;
    int marker = 0;
    const int left = 24;
    const int top = 24;
    const int right = 590;
    const int bottom = 130;
    for (int y = 0; y < 600; ++y) {
        const DWORD *row = reinterpret_cast<const DWORD *>(static_cast<const unsigned char *>(
            locked.pBits) + static_cast<size_t>(y) * locked.Pitch);
        for (int x = 0; x < 800; ++x) {
            const DWORD pixel = row[x] & 0x00FFFFFFu;
            if (x >= left && x < right && y >= top && y < bottom &&
                pixel != (kClearColor & 0x00FFFFFFu)) {
                ++painted;
            }
            if (x >= 700 && x < 760 && y >= 500 && y < 560 &&
                (row[x] & 0x00FFFFFFu) == 0x00FF00FFu) {
                ++marker;
            }
        }
    }

    backBuffer->UnlockRect();
    backBuffer->Release();

    if (!g_markerVisible && marker > 1000) {
        g_markerVisible = true;
    }
    return painted;
}

/* Draws a magenta square with our own D3D9 call, to prove the back-buffer
 * read-back path works independently of the plugin. */
void DrawMarker()
{
    struct MarkerVertex
    {
        float x, y, z, rhw;
        DWORD color;
    };

    const DWORD magenta = D3DCOLOR_XRGB(255, 0, 255);
    const MarkerVertex vertices[4] = {
        { 700.0f, 500.0f, 0.0f, 1.0f, magenta },
        { 760.0f, 500.0f, 0.0f, 1.0f, magenta },
        { 700.0f, 560.0f, 0.0f, 1.0f, magenta },
        { 760.0f, 560.0f, 0.0f, 1.0f, magenta }
    };

    g_device->SetVertexShader(nullptr);
    g_device->SetPixelShader(nullptr);
    g_device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    g_device->SetTexture(0, nullptr);
    g_device->SetRenderState(D3DRS_LIGHTING, FALSE);
    g_device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    g_device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, vertices, sizeof(MarkerVertex));
}

std::string g_bmpPath;
bool g_bmpSaved = false;

void SaveBackBufferBmp()
{
    if (g_device == nullptr || g_bmpSaved) {
        return;
    }

    IDirect3DSurface9 *backBuffer = nullptr;
    if (FAILED(g_device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer))) {
        return;
    }

    D3DLOCKED_RECT locked;
    if (FAILED(backBuffer->LockRect(&locked, nullptr, D3DLOCK_READONLY))) {
        backBuffer->Release();
        return;
    }

    const int width = 800;
    const int height = 600;
    BITMAPFILEHEADER fileHeader;
    BITMAPINFOHEADER infoHeader;
    ZeroMemory(&fileHeader, sizeof(fileHeader));
    ZeroMemory(&infoHeader, sizeof(infoHeader));
    fileHeader.bfType = 0x4D42;
    fileHeader.bfOffBits = sizeof(fileHeader) + sizeof(infoHeader);
    fileHeader.bfSize = fileHeader.bfOffBits + width * height * 4;
    infoHeader.biSize = sizeof(infoHeader);
    infoHeader.biWidth = width;
    infoHeader.biHeight = height;
    infoHeader.biPlanes = 1;
    infoHeader.biBitCount = 32;
    infoHeader.biCompression = BI_RGB;
    infoHeader.biSizeImage = width * height * 4;

    FILE *file = fopen(g_bmpPath.c_str(), "wb");
    if (file != nullptr) {
        fwrite(&fileHeader, sizeof(fileHeader), 1, file);
        fwrite(&infoHeader, sizeof(infoHeader), 1, file);
        for (int y = height - 1; y >= 0; --y) {
            const unsigned char *row = static_cast<const unsigned char *>(locked.pBits) +
                                       static_cast<size_t>(y) * locked.Pitch;
            fwrite(row, 4, width, file);
        }
        fclose(file);
        g_bmpSaved = true;
        printf("frame dump  : %s\n", g_bmpPath.c_str());
    }

    backBuffer->UnlockRect();
    backBuffer->Release();
}

void RenderFrame()
{
    if (g_device == nullptr) {
        return;
    }

    g_device->Clear(0, nullptr, D3DCLEAR_TARGET, kClearColor, 1.0f, 0);
    if (SUCCEEDED(g_device->BeginScene())) {
        DrawMarker();
        /* The plugin's EndScene hook draws the HUD at the end of this block. */
        g_device->EndScene();
    }

    if (g_overlayPixels == 0) {
        const int painted = CountOverlayPixels();
        if (painted > 0) {
            InterlockedExchange(&g_overlayPixels, painted);
            SaveBackBufferBmp();
        }
    }

    g_device->Present(nullptr, nullptr, nullptr, nullptr);
}

/* ------------------------------------------------------------------------- */
/* Timed test sequence                                                       */
/* ------------------------------------------------------------------------- */

void Wait(const DWORD milliseconds)
{
    DWORD waited = 0;
    while (waited < milliseconds && !g_sequenceDone) {
        Sleep(10);
        waited += 10;
    }
}

void ClickClient(const int x, const int y)
{
    if (g_window == nullptr) {
        return;
    }
    PostMessageA(g_window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
    Sleep(60);
    PostMessageA(g_window, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
}

DWORD WINAPI TestSequence(LPVOID)
{
    Wait(700);

    printf(">>> Ctrl+Space (play)\n");
    PressChord(VK_CONTROL, VK_SPACE);
    Wait(900);

    printf(">>> Ctrl+Right (scrub +10s)\n");
    PressChord(VK_CONTROL, VK_RIGHT);
    Wait(700);

    printf(">>> Ctrl+Right (scrub +10s)\n");
    PressChord(VK_CONTROL, VK_RIGHT);
    Wait(700);

    printf(">>> PgUp (volume +5%%)\n");
    PressChord(0, VK_PRIOR);
    Wait(500);

    printf(">>> PgDn (volume -5%%)\n");
    PressChord(0, VK_NEXT);
    Wait(500);

    printf(">>> Ctrl+Space (pause)\n");
    PressChord(VK_CONTROL, VK_SPACE);
    Wait(600);

    printf(">>> Ctrl+Up (next track)\n");
    PressChord(VK_CONTROL, VK_UP);
    Wait(800);

    printf(">>> F8 (show overlay)\n");
    PressChord(0, VK_F8);
    Wait(900);

    printf(">>> clicking the timeline\n");
    ClickClient(310, 86);
    Wait(700);

    printf(">>> F8 (hide overlay)\n");
    PressChord(0, VK_F8);
    Wait(400);

    InterlockedExchange(&g_sequenceDone, 1);
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Window / message loop                                                     */
/* ------------------------------------------------------------------------- */

LRESULT CALLBACK HostWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        case WM_CHAR:
            return 0;
        default:
            break;
    }
    return DefWindowProcA(hwnd, message, wParam, lParam);
}

bool CheckLogContains(const std::string &logText, const char *needle)
{
    return logText.find(needle) != std::string::npos;
}

std::string ReadWholeFile(const std::string &path)
{
    FILE *file = fopen(path.c_str(), "rb");
    if (file == nullptr) {
        return std::string();
    }
    std::string text;
    char buffer[4096];
    size_t read = 0;
    while ((read = fread(buffer, 1, sizeof(buffer), file)) > 0) {
        text.append(buffer, read);
    }
    fclose(file);
    return text;
}

/* AttachThreadInput trick so a freshly launched console process can reliably
 * take the foreground (and therefore receive the plugin's hotkeys). */
void ForceForeground(HWND hwnd)
{
    const HWND foreground = GetForegroundWindow();
    if (foreground == hwnd) {
        return;
    }
    const DWORD foregroundThread = foreground != nullptr
                                       ? GetWindowThreadProcessId(foreground, nullptr)
                                       : 0;
    const DWORD currentThread = GetCurrentThreadId();
    if (foregroundThread != 0) {
        AttachThreadInput(currentThread, foregroundThread, TRUE);
    }
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);
    SetFocus(hwnd);
    if (foregroundThread != 0) {
        AttachThreadInput(currentThread, foregroundThread, FALSE);
    }
}

} /* namespace */

int main(int argc, char **argv)
{
    const std::string dllPath = (argc > 1) ? argv[1] : "ets2_radio_mod.dll";
    const std::string tempRoot = TempDirectory();
    const std::string musicDir = tempRoot + "\\music";
    const std::string wavPath = musicDir + "\\test song.wav";
    const std::string logPath = tempRoot + "\\plugin.log";
    g_bmpPath = tempRoot + "\\overlay.bmp";

    EnsureDirectory(tempRoot);
    EnsureDirectory(musicDir);

    if (!WriteTestWav(wavPath, 30.0)) {
        printf("error: could not write test wav\n");
        return 1;
    }
    SetEnvironmentVariableA("ETS2_RADIO_MUSIC", musicDir.c_str());

    g_logFile = fopen(logPath.c_str(), "wb");
    printf("test wav   : %s\n", wavPath.c_str());
    printf("plugin log : %s\n\n", logPath.c_str());

    /* --- create the "game" window ------------------------------------- */
    WNDCLASSEXA windowClass;
    ZeroMemory(&windowClass, sizeof(windowClass));
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = HostWindowProc;
    windowClass.hInstance = GetModuleHandleA(nullptr);
    windowClass.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    windowClass.lpszClassName = "Ets2RadioTestHost";
    RegisterClassExA(&windowClass);

    g_window = CreateWindowExA(0, "Ets2RadioTestHost", "ETS2 radio mod test host",
                               WS_OVERLAPPEDWINDOW, 80, 80, 800, 600, nullptr, nullptr,
                               windowClass.hInstance, nullptr);
    if (g_window == nullptr) {
        printf("error: could not create window\n");
        return 1;
    }
    ShowWindow(g_window, SW_SHOWNORMAL);
    UpdateWindow(g_window);
    ForceForeground(g_window);
    Sleep(300);
    if (GetForegroundWindow() != g_window) {
        ForceForeground(g_window);
        Sleep(300);
    }

    printf("foreground : %s\n", GetForegroundWindow() == g_window ? "test host" : "another window");

    /* --- load and initialise the plugin (as ETS2 does, before it creates its
     *     D3D9 device) ------------------------------------------------------ */
    HMODULE module = LoadLibraryA(dllPath.c_str());
    if (module == nullptr) {
        printf("error: LoadLibrary(%s) failed (%lu)\n", dllPath.c_str(),
               static_cast<unsigned long>(GetLastError()));
        fclose(g_logFile);
        return 1;
    }

    typedef scs_result_t(SCSAPI_CALL *InitFn)(const scs_u32_t, const scs_telemetry_init_params_t *const);
    typedef void(SCSAPI_CALL *ShutdownFn)(void);

    InitFn init = reinterpret_cast<InitFn>(GetProcAddress(module, "scs_telemetry_init"));
    ShutdownFn shutdownFn = reinterpret_cast<ShutdownFn>(
        GetProcAddress(module, "scs_telemetry_shutdown"));

    if (init == nullptr || shutdownFn == nullptr) {
        printf("error: exports missing (init=%p shutdown=%p)\n", reinterpret_cast<void *>(init),
               reinterpret_cast<void *>(shutdownFn));
        FreeLibrary(module);
        fclose(g_logFile);
        return 1;
    }
    printf("exports    : scs_telemetry_init @ %p, scs_telemetry_shutdown @ %p\n\n",
           reinterpret_cast<void *>(init), reinterpret_cast<void *>(shutdownFn));

    /* Mirrors scs_telemetry_init_params_t but without const members, so the
     * test host can fill it in.  Layout is identical. */
    struct InitParams
    {
        const char *game_name;
        const char *game_version;
        scs_log_t log;
        scs_result_t(SCSAPI_CALL *register_for_channel)(const scs_string_t, const scs_u32_t,
                                                        const scs_u32_t,
                                                        const scs_telemetry_callback_t,
                                                        const scs_context_t);
        void(SCSAPI_CALL *unregister_from_channel)(const scs_string_t, const scs_u32_t);
    };

    InitParams params;
    ZeroMemory(&params, sizeof(params));
    params.game_name = "Euro Truck Simulator 2";
    params.game_version = "1.3.0 (test host)";
    params.log = &CaptureLog;
    params.register_for_channel = &StubRegister;
    params.unregister_from_channel = &StubUnregister;

    const scs_result_t initResult = init(
        SCS_TELEMETRY_VERSION_1_00,
        reinterpret_cast<const scs_telemetry_init_params_t *>(&params));
    printf("init       : result %u\n\n", static_cast<unsigned>(initResult));
    g_pluginReady = (initResult == SCS_RESULT_ok);

    /* --- create the "game" D3D9 device (after plugin init, like ETS2) --- */
    printf("d3d9       : %s\n\n", CreateDevice() ? "device created" : "unavailable");
    if (g_device == nullptr) {
        printf("error: D3D9 device creation failed; overlay cannot be tested\n");
    }

    /* --- run the interaction sequence while pumping messages ----------- */
    HANDLE sequenceThread = CreateThread(nullptr, 0, TestSequence, nullptr, 0, nullptr);

    MSG message;
    bool running = true;
    const DWORD startTick = GetTickCount();
    while (running) {
        while (PeekMessageA(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                running = false;
                break;
            }
            TranslateMessage(&message);
            DispatchMessageA(&message);
        }
        if (!running) {
            break;
        }
        RenderFrame();
        if (g_sequenceDone) {
            running = false;
        }
        if (GetTickCount() - startTick > 30000) {
            printf("warning: test sequence timed out\n");
            running = false;
        }
        Sleep(10);
    }

    WaitForSingleObject(sequenceThread, 5000);
    CloseHandle(sequenceThread);

    /* --- shut the plugin down (twice, the second call must be a no-op) -- */
    shutdownFn();
    shutdownFn();

    FreeLibrary(module);
    if (g_logFile != nullptr) {
        fclose(g_logFile);
        g_logFile = nullptr;
    }

    if (g_device != nullptr) {
        g_device->Release();
        g_device = nullptr;
    }
    DestroyWindow(g_window);

    /* --- verdict ------------------------------------------------------- */
    const std::string log = ReadWholeFile(logPath);

    struct Check
    {
        const char *needle;
        const char *description;
    };
    const Check checks[] = {
        { "ets2_radio_mod starting", "plugin initialised" },
        { "audio engine ready", "miniaudio engine started" },
        { "loaded 1 track(s)", "music folder scan found the test track" },
        { "track 1/1: test song.wav", "first track loaded" },
        { "game D3D9 device hooked", "EndScene/Reset hooks installed" },
        { "playing", "Ctrl+Space started playback" },
        { "seek +10s -> 00:1", "Ctrl+Right scrubbed forward 10 s" },
        { "volume 85%", "PgUp raised the volume" },
        { "volume 80%", "PgDn lowered the volume" },
        { "paused", "Ctrl+Space paused playback" },
        { "scrub -> 00:1", "timeline click scrubbed the track" },
        { "overlay shown", "F8 toggled the overlay on" },
        { "overlay hidden", "F8 toggled the overlay off" },
        { "ets2_radio_mod stopped", "clean shutdown" },
    };

    printf("\n===== results =====\n");
    bool allPassed = true;
    for (const Check &check : checks) {
        const bool ok = CheckLogContains(log, check.needle);
        printf("%s  %s\n", ok ? "PASS" : "FAIL", check.description);
        allPassed = allPassed && ok;
    }

    const bool overlayDrawn = g_overlayPixels > 1000;
    printf("%s  overlay pixels rendered (%ld)\n", overlayDrawn ? "PASS" : "FAIL",
           static_cast<long>(g_overlayPixels));
    allPassed = allPassed && overlayDrawn;

    const bool markerDrawn = g_markerVisible != 0;
    printf("%s  host back-buffer read-back works (magenta marker)\n",
           markerDrawn ? "PASS" : "FAIL");
    allPassed = allPassed && markerDrawn;

    printf("\n%s\n", allPassed ? "ALL TESTS PASSED" : "SOME TESTS FAILED");
    return allPassed ? 0 : 2;
}
