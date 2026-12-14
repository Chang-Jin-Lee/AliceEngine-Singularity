// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Asset/Gltf.h
//
// glTF 2.0 바이너리(.glb)와 그 위의 VRM(.vrm, 0.x·1.0)을 읽어 그릴 수 있는 정적 모델로 만든다.
//
// 읽는 것: 메시·노드 계층·스킨(바인드 포즈를 한 번 CPU 스키닝)·재질 기본색과 텍스처·알파 모드.
// 안 읽는 것(아직): 애니메이션·모프 타깃·희소(sparse) 접근자·KHR 확장 대부분·외부 파일을 가리키는 .gltf.
//
// 좌표: glTF 는 오른손(+Y 위, 모델 앞 +Z). 엔진은 왼손(D3D)이다. 결과는 **엔진 좌표, 모델 앞이 +Z**,
// 발이 원점 근처, 단위 미터. VRM 0.x 는 앞이 -Z 로 저장되므로 따로 돌린다.
//
// 스킨 메시는 구운 정점(vertices)과 함께 바인드 공간 정점·JOINTS/WEIGHTS·스켈레톤도 보관한다(MON-09).
// 런타임 스키닝은 그것으로 매 프레임 다시 굽는다.
//
// 이미지는 원래 바이트(PNG/JPEG) 그대로 넘긴다. 디코드는 렌더러가 한다(Windows 는 WIC).
// 그래서 이 모듈은 플랫폼과 무관하고 세 플랫폼 CI 에서 테스트된다.
#pragma once

#include "Asset/Skeleton.h"
#include "Foundation/Math.h"
#include "Foundation/Result.h"

#include <span>
#include <string>
#include <vector>

namespace alice::asset {

struct ModelVertex {
    float px = 0, py = 0, pz = 0;
    float nx = 0, ny = 1, nz = 0;
    float u = 0, v = 0;
};

enum class AlphaMode : u8 { Opaque, Mask, Blend };

struct ModelMaterial {
    std::string name;
    math::Vec4  baseColor{1, 1, 1, 1};
    i32         image = -1;            ///< images 의 인덱스. 없으면 -1
    AlphaMode   alpha = AlphaMode::Opaque;
    float       alphaCutoff = 0.5f;
};

struct ModelImage {
    std::vector<u8> bytes;   ///< PNG/JPEG 파일 바이트 그대로
    std::string     mime;
};

struct ModelPrimitive {
    std::vector<ModelVertex> vertices;      ///< 엔진 좌표, 바인드 포즈(+팔 내리기)로 구운 정점
    std::vector<u32>         indices;       ///< 엔진 좌표의 앞면 감김(시계 방향)
    i32                      material = -1;
    // ── 스킨 메시만(아니면 전부 비어 있고 skin = -1) ──
    int                      skin = -1;     ///< glTF skins 의 인덱스
    std::vector<u16>         joints4;       ///< 정점마다 4개, 그 스킨의 joints 배열 인덱스
    std::vector<float>       weights4;      ///< 정점마다 4개, JOINTS_0 과 짝
    std::vector<ModelVertex> bindVertices;  ///< 거울 전 glTF 공간의 바인드 정점(파일 값 그대로)
};

struct Model {
    std::vector<ModelPrimitive> primitives;
    std::vector<ModelMaterial>  materials;
    std::vector<ModelImage>     images;
    math::Vec3 boundsMin{0, 0, 0}, boundsMax{0, 0, 0};
    int         vrm = 0;      ///< 0 = 일반 glTF, 1 = VRM 0.x, 2 = VRM 1.0
    std::string title;        ///< VRM meta 의 제목/이름 (없으면 빈 문자열)
    u32 triangleCount = 0;
    Skeleton    skeleton;     ///< skins[0] 의 관절(파일 바인드 TRS). 스킨이 없으면 joints 가 비어 있다
};

struct LoadOptions {
    /// VRM 의 T 포즈 팔을 이만큼(도) 내린다. 0 이면 바인드 포즈 그대로. 일반 glTF 에는 영향 없음.
    float armDownDegrees = 70.0f;
};

/// 파일에서 읽는다. 확장자와 무관하게 내용(매직 'glTF')으로 판단한다.
/// 파일 전체를 읽지 않고 GLB 머리글만 확인한다(마법 수·버전·길이 ≤ 파일 크기).
/// 게임을 불러올 때 "모델 자리에 엉뚱한 파일(LFS 포인터, .gltf 텍스트, 잘린 파일)이 있는가" 를 싸게 가린다.
Status ProbeGlb(const std::string& path);

Result<Model> LoadModel(const std::string& path, const LoadOptions& options = {});

/// 메모리의 GLB 를 읽는다. diagName 은 진단에 쓸 이름(보통 경로).
Result<Model> ParseGlb(std::span<const u8> bytes, std::string_view diagName, const LoadOptions& options = {});

} // namespace alice::asset
