// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Asset/Skeleton.h
//
// 런타임 스켈레톤: 관절마다 부모 인덱스, 바인드 지역 TRS, 역바인드 행렬.
// 행렬은 엔진 규약(행 우선 저장, 행벡터 v * M)을 따른다.
#pragma once

#include <map>
#include <span>
#include <string>
#include <vector>

#include "Foundation/Core.h"   // alice::i32
#include "Foundation/Math.h"   // alice::math::Vec3/Vec4/Mat4

namespace alice::asset {

struct Joint {
    i32 parent = -1;          // -1 = 루트
    math::Vec3 t{0, 0, 0};    // 이동
    math::Vec4 r{0, 0, 0, 1}; // 회전 쿼터니언 (x, y, z, w)
    math::Vec3 s{1, 1, 1};    // 크기
    math::Mat4 inverseBind;   // 역바인드(월드 계산에는 쓰지 않는다)
};

struct Skeleton {
    std::vector<Joint> joints;
    std::map<std::string, i32> humanoid; // 휴머노이드 뼈 이름 → 관절 인덱스
};

/// 관절 월드 행렬을 반복문으로 계산한다(재귀 없음, 부모 사슬은 명시 스택).
///   지역 = Scale(s) · RotationQuat(r) · Translation(t),  월드 = 지역 × 부모월드.
/// rotationOverride 가 비어 있지 않으면 관절 i 의 r 대신 rotationOverride[i] 를 쓴다.
/// 단 (0,0,0,0) 은 "덮어쓰지 않음" 표시다. 부모가 자식보다 뒤에 와도 된다.
/// 부모 사슬이 순환하면 그 관절의 월드는 지역 행렬만 쓴다.
std::vector<math::Mat4> JointWorlds(const Skeleton& skeleton,
                                    std::span<const math::Vec4> rotationOverride);

struct Model;        // Asset/Gltf.h (Gltf.h 가 이 헤더를 포함하므로 전방 선언)
struct ModelVertex;

/// 포즈로 다시 스키닝한다. outPerPrimitive[i] = model.primitives[i] 의 엔진 좌표 정점.
///   J_k = inverseBind_k × World_k (행벡터),  p' = Σ w·(p × J) / Σw,  n' = 같은 식(방향만) 후 정규화.
///   그 뒤 거울을 **마지막에 한 번**: vrm == 1(VRM 0.x) 이면 z, 아니면 x 를 뒤집는다.
/// 비스킨 프리미티브(bindVertices 가 비었거나 skin != 0 — 스켈레톤은 skins[0] 만)는 구운 vertices 를 그대로 복사한다.
/// 가중치 합이 0 인 정점은 바인드 위치를 그대로 거울만 한다. rotationOverride 는 JointWorlds 와 같은 규약.
void SkinPose(const Model& model, std::span<const math::Vec4> rotationOverride,
              std::vector<std::vector<ModelVertex>>& outPerPrimitive);

} // namespace alice::asset
