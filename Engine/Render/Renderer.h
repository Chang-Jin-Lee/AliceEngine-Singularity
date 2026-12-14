// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Render/Renderer.h
//
// Play 런타임이 낸 Frame 을 화면에 그리는 플레이어용 렌더러.
//
// 왜 RHI 를 거치지 않는가: RHI(MON-01)는 백엔드 중립 계약까지만 있고 D3D11 백엔드(MON-02)가
// 비어 있다. 게임을 먼저 화면에 띄워 무엇이 필요한지 알아낸 뒤, 그 요구로 RHI 백엔드를 채운다.
// 이 클래스의 공개면은 Frame 하나뿐이라 나중에 안쪽을 RHI 로 바꿔도 플레이어는 그대로다.
//
// 서드파티 없음: d3d11 / dxgi / d3dcompiler_47 / GDI / WIC 는 Windows 가 주는 것이다.
#pragma once

#include "Foundation/Result.h"
#include "Play/Game.h"

#include <memory>
#include <string>

namespace alice::render {

struct RendererStats {
    u32 drawCalls = 0;
    u32 textQuads = 0;
    u32 textCacheEntries = 0;
};

class Renderer {
public:
    ~Renderer();

    /// hwnd 는 HWND. 헤더에 windows.h 를 끌어오지 않으려고 void* 로 받는다.
    /// hwnd 가 nullptr 이면 창 없이 텍스처에 그린다(오프스크린). 데스크톱이 없는 세션
    /// (SSH·서비스·CI)에서도 스크린샷 QA 가 되게 하려는 것이다. 그때 Present 는 아무것도 안 한다.
    static Result<std::unique_ptr<Renderer>> Create(void* hwnd, int width, int height, bool vsync);

    void Resize(int width, int height);
    void Draw(const play::Frame& frame);
    void Present();

    /// 지금 그린 백버퍼를 PNG 로 저장한다 (자동 QA·스크린샷). Draw 뒤, Present **전에** 부른다 —
    /// 플립 스왑체인은 Present 뒤 백버퍼를 버린다.
    Status SaveScreenshot(const std::string& path);

    const RendererStats& Stats() const;

    struct Impl;
private:
    explicit Renderer(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

} // namespace alice::render
