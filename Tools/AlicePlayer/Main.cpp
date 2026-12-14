// SPDX-License-Identifier: MIT
// AlicePlayer — 게임 폴더 하나를 창에서 플레이한다.
//
//   AlicePlayer.exe Games/PuddingBrake
//   AlicePlayer.exe Games/PuddingBrake --replay="Drive*60" --until="state == \"drive\"" --shot=out.png
//
// 판정은 Play 런타임의 고정 스텝(기본 60Hz)이 한다. 화면 주사율과 무관하게 같은 입력이면 같은 결과다.
// --shot 모드는 실시간이 아니라 리플레이를 즉시 계산한 뒤 한 장면을 그려 저장하고 끝난다.
// 사람 없이 화면을 확인하는 자동 QA(허브 Qwen 비전 검수 등)가 이걸 쓴다.
#include "Audio/SynthAudio.h"
#include "Foundation/FileSystem.h"
#include "Foundation/Log.h"
#include "Foundation/StringUtil.h"
#include "Doc/Document.h"
#include "Play/Driver.h"
#include "Play/Game.h"
#include "Render/Renderer.h"
#include "Runtime/Engine/FrameLoop.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <xinput.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace alice;

namespace {

struct Options {
    std::string game;
    std::string replay;
    std::string until;
    std::string shot;
    int width = 0, height = 0;
    bool mute = false;
};

std::string Narrow(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<usize>(std::max(0, n - 1)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring Widen(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<usize>(std::max(0, n - 1)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

Options ParseOptions() {
    Options o;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; ++i) {
        const std::string a = Narrow(argv[i]);
        auto value = [&](const char* name) -> const char* {
            const std::string prefix = std::string("--") + name + "=";
            return a.rfind(prefix, 0) == 0 ? a.c_str() + prefix.size() : nullptr;
        };
        if (const char* v = value("replay")) o.replay = v;
        else if (const char* v2 = value("until")) o.until = v2;
        else if (const char* v3 = value("shot")) o.shot = v3;
        else if (const char* v4 = value("width")) o.width = std::atoi(v4);
        else if (const char* v5 = value("height")) o.height = std::atoi(v5);
        else if (a == "--mute") o.mute = true;
        else if (!a.empty() && a[0] != '-') o.game = a;
    }
    LocalFree(argv);
    return o;
}

// ── 입력: 바인딩 이름 → 가상 키 ─────────────────────────────────────────
int KeyCode(std::string_view key) {
    static const std::map<std::string, int, std::less<>> named = {
        {"space", VK_SPACE}, {"enter", VK_RETURN}, {"escape", VK_ESCAPE}, {"tab", VK_TAB},
        {"left", VK_LEFT}, {"right", VK_RIGHT}, {"up", VK_UP}, {"down", VK_DOWN},
        {"shift", VK_SHIFT}, {"control", VK_CONTROL}, {"backspace", VK_BACK},
    };
    if (auto it = named.find(key); it != named.end()) return it->second;
    if (key.size() == 1) {
        const char c = key[0];
        if (c >= 'a' && c <= 'z') return 'A' + (c - 'a');
        if (c >= '0' && c <= '9') return c;
    }
    return 0;
}

WORD PadButton(std::string_view b) {
    static const std::map<std::string, int, std::less<>> m = {
        {"a", XINPUT_GAMEPAD_A}, {"b", XINPUT_GAMEPAD_B}, {"x", XINPUT_GAMEPAD_X}, {"y", XINPUT_GAMEPAD_Y},
        {"menu", XINPUT_GAMEPAD_START}, {"start", XINPUT_GAMEPAD_START}, {"view", XINPUT_GAMEPAD_BACK},
        {"lb", XINPUT_GAMEPAD_LEFT_SHOULDER}, {"rb", XINPUT_GAMEPAD_RIGHT_SHOULDER},
        {"dpad.left", XINPUT_GAMEPAD_DPAD_LEFT}, {"dpad.right", XINPUT_GAMEPAD_DPAD_RIGHT},
        {"dpad.up", XINPUT_GAMEPAD_DPAD_UP}, {"dpad.down", XINPUT_GAMEPAD_DPAD_DOWN},
    };
    auto it = m.find(b);
    return it == m.end() ? WORD{0} : static_cast<WORD>(it->second);
}

struct Window {
    HWND hwnd = nullptr;
    bool keys[256] = {};
    bool mouseLeft = false;
    bool focused = true;
    bool resized = false;
    bool quit = false;
    int width = 0, height = 0;
};
Window g_win;

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        if (wp < 256) g_win.keys[wp] = true;
        if (wp == VK_F4 && (GetKeyState(VK_MENU) & 0x8000)) g_win.quit = true;
        return 0;
    case WM_KEYUP: case WM_SYSKEYUP:
        if (wp < 256) g_win.keys[wp] = false;
        return 0;
    case WM_LBUTTONDOWN: g_win.mouseLeft = true; SetCapture(hwnd); return 0;
    case WM_LBUTTONUP: g_win.mouseLeft = false; ReleaseCapture(); return 0;
    case WM_KILLFOCUS:
        // 창을 떠나면 눌린 상태를 비운다 — 다시 돌아왔을 때 버튼이 붙어 있지 않게.
        g_win.focused = false;
        std::fill(std::begin(g_win.keys), std::end(g_win.keys), false);
        g_win.mouseLeft = false;
        return 0;
    case WM_SETFOCUS: g_win.focused = true; return 0;
    case WM_SIZE:
        g_win.width = LOWORD(lp);
        g_win.height = HIWORD(lp);
        g_win.resized = true;
        return 0;
    case WM_CLOSE: g_win.quit = true; return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    default: break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

std::set<std::string> HeldActions(const play::Game& game) {
    std::set<std::string> held;
    XINPUT_STATE pad{};
    const bool hasPad = XInputGetState(0, &pad) == ERROR_SUCCESS;
    for (const play::InputActionInfo& a : game.InputActions()) {
        for (const std::string& b : a.bindings) {
            if (b.rfind("key.", 0) == 0) {
                const std::string k = b.substr(4);
                if (a.type == "axis" && k.size() == 2 && KeyCode(k.substr(0, 1)) && KeyCode(k.substr(1, 1))) {
                    if (g_win.keys[KeyCode(k.substr(0, 1))]) held.insert(a.name + "-");
                    if (g_win.keys[KeyCode(k.substr(1, 1))]) held.insert(a.name + "+");
                    continue;
                }
                const int vk = KeyCode(k);
                if (vk && g_win.keys[vk]) held.insert(a.name);
            } else if (b == "mouse.left") {
                if (g_win.mouseLeft) held.insert(a.name);
            } else if (b.rfind("gamepad.", 0) == 0 && hasPad) {
                const WORD bit = PadButton(b.substr(8));
                if (bit && (pad.Gamepad.wButtons & bit)) held.insert(a.name);
            }
        }
    }
    return held;
}

bool g_headless = false;   // --shot: 창도 대화상자도 없다. 데스크톱 없는 세션(SSH·CI)에서 멈추지 않게.

int Fail(const std::string& message) {
    std::fprintf(stderr, "%s\n", message.c_str());
    if (!g_headless && !GetConsoleWindow()) MessageBoxW(nullptr, Widen(message).c_str(), L"AlicePlayer", MB_ICONERROR);
    return 1;
}

} // namespace

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetConsoleOutputCP(CP_UTF8);
    Options opt = ParseOptions();
    g_headless = !opt.shot.empty();
    if (opt.game.empty()) {
        return Fail("게임 폴더를 주십시오. 예) AlicePlayer.exe Games/PuddingBrake\n"
                    "Games/<게임>/Play.bat 을 더블클릭해도 됩니다.");
    }

    DiagnosticBag diags;
    std::unique_ptr<play::Game> game = play::Game::Load(opt.game, diags);
    if (!game) return Fail("게임을 불러오지 못했습니다:\n\n" + diags.ToPretty());

    const math::Vec2i size = game->WindowSize();
    const int w = opt.width ? opt.width : size.x;
    const int h = opt.height ? opt.height : size.y;

    if (!opt.shot.empty()) {
        // 리플레이를 즉시 계산하고, 창 없이 텍스처에 한 장 그려 PNG 로 남긴다.
        if (!opt.replay.empty() || !opt.until.empty()) {
            play::ReplayResult rr = play::RunReplay(*game, opt.replay, opt.until);
            if (!rr.ok) return Fail("리플레이 실패: " + rr.error);
        }
        auto off = render::Renderer::Create(nullptr, w, h, false);
        if (!off) return Fail(off.Error().message + "\n" + off.Error().hint);
        play::Frame shotFrame;
        game->BuildFrame(shotFrame);
        off.Value()->Draw(shotFrame);
        if (Status s = off.Value()->SaveScreenshot(opt.shot); !s) return Fail(s.Error().message);
        if (game->LocalAssetCount() > 0) {
            // 이 그림에는 그 PC 의 개인 애셋(LocalAssets.yaml)이 들어 있다. 저장소·PR·공개 페이지에 올리면 안 된다.
            std::fprintf(stderr, "주의: 개인 모델 %u개가 그려졌다 (LocalAssets.yaml). 이 스크린샷은 공개하지 마십시오.\n",
                         game->LocalAssetCount());
        }
        std::printf("screenshot: %s (tick %llu)\n", opt.shot.c_str(),
                    static_cast<unsigned long long>(game->TickCount()));
        return 0;
    }

    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512))  /* IDC_ARROW */;
    wc.lpszClassName = L"AlicePlayer";
    RegisterClassExW(&wc);
    RECT rc{0, 0, w, h};
    const DWORD style = WS_OVERLAPPEDWINDOW;
    AdjustWindowRect(&rc, style, FALSE);
    const std::wstring title = Widen(game->Name() + " — AliceEngine");
    g_win.hwnd = CreateWindowExW(0, wc.lpszClassName, title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT,
                                 rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, wc.hInstance, nullptr);
    if (!g_win.hwnd) return Fail("창을 만들지 못했습니다");
    ShowWindow(g_win.hwnd, SW_SHOW);
    RECT client;
    GetClientRect(g_win.hwnd, &client);
    g_win.width = client.right;
    g_win.height = client.bottom;

    auto renderer = render::Renderer::Create(g_win.hwnd, g_win.width, g_win.height, true);
    if (!renderer) return Fail(renderer.Error().message + "\n" + renderer.Error().hint);
    render::Renderer& r = *renderer.Value();
    g_win.resized = false;

    audio::SynthAudio audio;
    audio.SetMuted(opt.mute);

    // 누산·클램프·프로파일러 프레임은 엔진 루프(Runtime/Engine/FrameLoop)가, 한 프레임의 순서는
    // Play/Driver 가 맡는다. 여기 남은 것은 OS 에 닿는 부분뿐이다.
    // 상한 8 스텝(60Hz 에서 133ms)은 이 플레이어가 원래 쓰던 값 — 창을 끌다 멈춘 뒤 몰아치지 않게.
    runtime::SteadyFrameClock clock;
    runtime::FrameLoopConfig loopConfig;
    loopConfig.fixedDeltaSeconds = game->FixedDelta();
    // 창을 끌다 멈춘 뒤 몰아치지 않게 자르되, 상한은 최소 0.1초 분량이다 — 200Hz 리듬 게임(HushHonk)에서
    // 8스텝(40ms)으로 자르면 프레임 하나만 늦어도 곡 시계가 느려진다. 60Hz 게임은 예전처럼 8스텝.
    const f64 tick = game->FixedDelta();
    loopConfig.maxStepsPerFrame = tick > 0 ? std::max<u32>(8, static_cast<u32>(std::ceil(0.1 / tick))) : 8;
    Result<runtime::FrameLoop> loop = runtime::FrameLoop::Create(loopConfig, clock);
    if (!loop) return Fail(loop.Error().message + "\n" + loop.Error().hint);
    {
        // Game::Load 가 이미 스키마(예산 하한 포함)로 검증한 문서다. 예산만 다시 읽어 프로파일러에 건다.
        doc::Document project;
        DiagnosticBag budgetDiags;
        const std::string projectPath = fs::Join(game->Directory(), "project.yaml");
        if (doc::LoadDocument(projectPath, project, budgetDiags)) runtime::ApplyProjectBudgets(project.root, budgetDiags);
        budgetDiags.SetFileIfEmpty(projectPath);
        if (budgetDiags.HasErrors()) return Fail("프로젝트 예산(budgets)이 잘못됐습니다:\n\n" + budgetDiags.ToPretty());
    }

    play::HostHooks hooks;
    hooks.sampleInput = [&] { return HeldActions(*game); };
    hooks.visible = [&] { return g_win.width > 0 && g_win.height > 0 && !IsIconic(g_win.hwnd); };
    hooks.playSound = [&](const play::SoundRequest& s) { audio.Play(fs::Join(game->ContentRoot(), s.sound), s.volume); };
    hooks.updateAudio = [&] { audio.Update(); };
    hooks.draw = [&](const play::Frame& f) { r.Draw(f); };
    hooks.present = [&] { r.Present(); };
    play::FrameDriver driver(*game, *loop, std::move(hooks));
    MSG msg;
    while (!g_win.quit) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) g_win.quit = true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (g_win.quit) break;
        if (g_win.resized) {
            r.Resize(g_win.width, g_win.height);
            g_win.resized = false;
        }
        // 창 포커스는 입력과 같이 프레임마다 한 번 넘긴다(app.focused). 그 프레임의 모든 스텝이 같은 값을 본다.
        game->SetFocused(g_win.focused);
        driver.RunFrame();
        if (!driver.LastFrameVisible()) Sleep(16);
    }
    for (const Diagnostic& d : game->RuntimeDiagnostics().Items()) std::fprintf(stderr, "%s\n", d.ToLine().c_str());
    return 0;
}
