// SPDX-License-Identifier: MIT
#pragma once

#include <map>
#include <string>
#include <span>
#include <vector>

#include "Foundation/Core.h"   // i32 — 확신 없음, 실제 정의에 맞춰 조정
#include "Foundation/Math.h"   // math::Vec3/Vec4/Mat4

namespace alice::asset {

struct Joint {
    i32 parent = -1;          // -1 = 루트(월드 원점 = 지역 행렬 그대로)
    math::Vec3 t{0, 0, 0};    // Translation(행벡터·행우진 convention)
    math::Vec4 r{0, 0, 0, 1}; // Rotation quaternion (x, y, z, w)
    math::Vec3 s{1, 1, 1};    // Scale
    math::Mat4 inverseBind;   // glTF inverse bind — 월드 계산은 쓰지 않으나 보존
};

struct Skeleton {
    std::vector<Joint> joints;
    std::map<std::string, i32> humanoid;
};

//关节(관절)의 월드 행렬을 반복문으로 계산한다(재귀 금지, 부모 사슬은 명시 스택).
//  지역 = Scale·RotationQuat(r)·Translation(t),  월드 = 지역 × 부모월드.
// rotationOverride가 비어 있지 않으면关节 i의 r 대신 override[i]를 쓴다
// (override가 w==0이고 xyz==0이면 덮어쓰지 않음 = identity marker).
// 순환이면 그 关节은 地域(local) 행렬만 쓴다.
std::vector<math::Mat4> JointWorlds(const Skeleton&, std::span<const math::Vec4> rotationOverride);

} // namespace alice::asset
