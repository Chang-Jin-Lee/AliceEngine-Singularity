// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Asset/Pose.h
//
// 절차 포즈(MON-09 S4): 휴머노이드 뼈 이름으로 쓰는 idle / walk / wave.
// 결과는 JointWorlds·SkinPose 의 rotationOverride 규약 그대로다.
#pragma once

#include <string_view>
#include <vector>

#include "Asset/Skeleton.h"
#include "Foundation/Math.h"

namespace alice::asset {

/// 절차 포즈 하나를 시각 t(초)에서 계산한다.
///   name: "idle"(가슴·척추 숨쉬기 ±2°, 4초 주기)
///         "walk"(허벅지 ±25°, 무릎 0..40°, 팔 반대 위상 ±20°, 1초 주기)
///         "wave"(오른팔을 들어 아래팔로 손 흔들기)
///   모든 포즈에 기본(rest) 항목 "위팔 내리기 70°" 가 들어 있다.
/// 반환: 크기 = skeleton.joints.size(). 관절 i 의 지역 회전 q = qBind ⊗ qDelta (x, y, z, w).
///   포즈가 건드리지 않는 관절, 휴머노이드 이름이 없는 뼈는 (0,0,0,0) = "덮어쓰지 않음".
///   알 수 없는 name 이면 빈 벡터.
/// 축은 glTF/VRM 휴머노이드 규약(+Y 위, 모델 앞 +Z, 모델 왼쪽 +X)으로 적는다.
/// 바인드에서 왼팔이 -X 쪽이면(VRM 0.x 는 앞이 -Z) X·Z 축 각도의 부호를 뒤집어 같은 동작이 되게 한다.
std::vector<math::Vec4> ProceduralPose(const Skeleton& skeleton, std::string_view name, double t);

} // namespace alice::asset
