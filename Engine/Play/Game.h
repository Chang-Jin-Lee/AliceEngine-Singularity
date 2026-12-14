// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Play/Game.h
//
// 게임 폴더(project.yaml) 하나를 읽어 **고정 스텝으로 굴리는** 최소 런타임.
//
// 왜 ECS(Runtime/World)와 따로 있는가: 씬 로더(SID-03)와 렌더 추출이 아직 없어서,
// 첫 이식 게임(PuddingBrake)을 끝까지 돌리는 데 필요한 만큼만 여기서 먼저 닫는다.
// 계약(규칙은 스냅샷을 읽고, 동사만 상태를 바꾼다)은 Runtime/Rules.h 와 같다.
// ECS 로 옮길 때 바뀌는 것은 상태 저장소이지 콘텐츠 문서가 아니다.
//
// 한 틱의 순서 (항상 이 순서이고, 문서 안의 규칙 순서와 무관하게 같은 결과를 낸다):
//   1. 입력 스냅샷 — 이번 틱에 눌린/떼어진/눌려 있는 행동
//   2. derive — 순수 계산식을 의존 순서대로 평가 (변수 스냅샷 + 입력 + 시간만 읽는다)
//   3. 규칙 — 모든 when 을 같은 스냅샷으로 평가하고, 참인 규칙의 동작 인자를 지금 계산
//   4. 적용 — 모아 둔 동작을 (문서 순서, 규칙 순서, 동작 순서)로 실행
//
// 규칙은 when 이 **참인 동안 매 틱** 실행된다(레벨 트리거). 한 번만이면 once: true,
// 눌린 순간만이면 input.pressed(...) 를 쓴다.
#pragma once

#include "Doc/Value.h"
#include "Foundation/Diagnostic.h"
#include "Foundation/Math.h"
#include "Foundation/Result.h"
#include "Verbs/Expression.h"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace alice::play {

using doc::Value;

// ── 렌더러에게 넘기는 한 프레임. 그래픽 API 를 모른다 ─────────────────────
struct DrawPrimitive {
    std::string  shape;      ///< cube | sphere | cylinder | plane | cone
    math::Mat4   world;
    math::Vec4   color;
};

struct DrawMesh {
    std::string  asset;      ///< 해석된 모델 파일 경로(.glb/.vrm). Game 이 LocalAssets → Assets/ 순으로 찾았다
    math::Mat4   world;
    math::Vec4   tint{1, 1, 1, 1};
    /// 절차 포즈 이름(animator.pose 또는 bind.pose). 비면 로드 때 구운 정적 정점을 그린다.
    std::string  pose;
    /// 포즈 시각(초) = 게임 시간 × animator.speed. 고정 스텝 틱에서 나오므로 리플레이가 결정적이다.
    double       poseTime = 0;
};

struct DrawLabel {
    std::string  text;
    float        x = 0, y = 0;   ///< 1920×1080 가상 화면의 픽셀 좌표 (정렬 기준점) = anchor·화면 + offset
    float        anchorX = 0, anchorY = 0;   ///< 붙을 화면 가장자리 0..1 (0,0 왼쪽 위). 렌더러가 실제 창 크기에 붙인다
    float        offsetX = 0, offsetY = 0;   ///< 가장자리에서 떨어진 거리(가상 화면 px)
    float        size = 32;      ///< 같은 가상 화면 기준 글자 높이(px)
    int          align = -1;     ///< -1 왼쪽, 0 가운데, 1 오른쪽
    math::Vec4   color{1, 1, 1, 1};
    bool         shadow = true;
};

struct FrameCamera {
    math::Vec3 position{0, 2, -6};
    math::Vec3 target{0, 0, 0};
    float      fov = 60, nearZ = 0.1f, farZ = 500;
    math::Vec4 clear{0.1f, 0.11f, 0.14f, 1};
};

struct FrameLight {
    math::Vec3 direction{0.3f, -1, 0.4f};
    math::Vec4 color{1, 1, 1, 1};
    float      intensity = 1;
    math::Vec4 ambient{0.25f, 0.27f, 0.32f, 1};
};

struct Frame {
    FrameCamera                 camera;
    FrameLight                  light;
    std::vector<DrawPrimitive>  primitives;
    std::vector<DrawMesh>       meshes;
    std::vector<DrawLabel>       texts;
};

struct InputActionInfo {
    std::string              name;
    std::string              type;      ///< button | axis | axis2
    std::vector<std::string> bindings;  ///< key.space, gamepad.a ...
};

/// 이번 틱에 소리를 내라는 요청. 플레이어가 재생한다(헤드리스면 버린다).
struct SoundRequest {
    std::string sound;       ///< 콘텐츠 루트(project.yaml contentRoot) 기준 sound 문서 경로
    f64         volume = 1;
};

class Game {
public:
    ~Game();
    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;

    /// projectDir/project.yaml 과 시작 씬, 씬이 참조하는 behavior 를 읽어 검증한다.
    /// 오류가 하나라도 있으면 nullptr. 진단에는 파일·위치·고치는 법이 붙는다.
    static std::unique_ptr<Game> Load(const std::string& projectDir, DiagnosticBag& diagnostics);

    /// 고정 스텝 하나. held = 지금 눌려 있는 행동 이름들.
    void Tick(const std::set<std::string>& held);

    /// 화면 비율에 맞춰 현재 상태의 프레임을 만든다. 상태를 바꾸지 않는다.
    void BuildFrame(Frame& out) const;

    /// 식 하나를 지금 상태로 평가한다 (CLI/테스트/디버그 HUD 용). 실패하면 진단.
    Result<Value> Query(std::string_view expression) const;

    std::vector<SoundRequest> TakeSounds();

    const std::string& Name() const;
    const std::string& Directory() const;
    /// project.yaml 의 contentRoot. behavior·sound 경로의 기준이다.
    const std::string& ContentRoot() const;
    /// 그 PC 의 LocalAssets.yaml 로 해석된 개인 모델 수. 스크린샷 등을 공개할 때 확인한다.
    u32 LocalAssetCount() const;
    f64  FixedDelta() const;
    u64  TickCount() const;
    math::Vec2i WindowSize() const;
    const std::vector<InputActionInfo>& InputActions() const;
    /// 실행 중 생긴 평가 오류(같은 식은 한 번만 남긴다).
    const DiagnosticBag& RuntimeDiagnostics() const;

    struct Impl;
private:
    explicit Game(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

/// 리플레이 한 줄: "Drive*82, -*40, Drive*58, -@order == 1" — 쉼표로 나눈 단계를 차례로.
///   행동*N   그 행동(들)을 N 틱 동안 누른다. '-' 는 아무것도 누르지 않음, 여러 행동은 '+' 로 잇는다
///   행동@식  식이 참이 될 때까지 누른다 (식에 쉼표를 쓰지 않는다)
/// 끝난 뒤에는 until 식이 참이 되거나 maxTicks 가 될 때까지 아무것도 누르지 않는다.
/// until 이 비면 단계만 실행하고 끝낸다.
struct ReplayResult {
    bool ok = false;           ///< until 이 참이 되어 끝났는지
    u64  ticks = 0;
    std::string error;
};
ReplayResult RunReplay(Game& game, std::string_view script, std::string_view until,
                       u64 maxTicks = 60 * 120);

} // namespace alice::play
