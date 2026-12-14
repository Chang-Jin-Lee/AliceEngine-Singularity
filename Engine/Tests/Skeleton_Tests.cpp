// SPDX-License-Identifier: MIT
// 런타임 스켈레톤 — 관절 월드 계산(반복문).
#include "TestFramework.h"

#include "Asset/Skeleton.h"
#include "Foundation/Math.h"

#include <cmath>
#include <vector>

using namespace alice;

namespace {

constexpr float kHalfSqrt2 = 0.70710678f;

bool Near(const math::Vec3& a, const math::Vec3& b, float eps = 1e-5f) {
    return std::fabs(a.x - b.x) < eps && std::fabs(a.y - b.y) < eps && std::fabs(a.z - b.z) < eps;
}

/// 부모(Y축 90°) + 자식(t = (1,0,0)). parentIndex/childIndex 로 배열 순서를 바꾼다.
asset::Skeleton TwoJoints(i32 parentIndex, i32 childIndex) {
    asset::Skeleton sk;
    sk.joints.resize(2);
    asset::Joint& parent = sk.joints[static_cast<usize>(parentIndex)];
    asset::Joint& child = sk.joints[static_cast<usize>(childIndex)];
    parent.parent = -1;
    parent.r = {0.0f, kHalfSqrt2, 0.0f, kHalfSqrt2};
    child.parent = parentIndex;
    child.t = {1, 0, 0};
    return sk;
}

} // namespace

ALICE_TEST(Skeleton, ChildOfYRotatedParentLandsOnMinusZ) {
    const asset::Skeleton sk = TwoJoints(0, 1);
    const std::vector<math::Mat4> w = asset::JointWorlds(sk, {});
    ALICE_REQUIRE(w.size() == 2);
    ALICE_CHECK(Near(w[1].TransformPoint({0, 0, 0}), {0, 0, -1}));
}

ALICE_TEST(Skeleton, ParentStoredAfterChildGivesSameResult) {
    const asset::Skeleton sk = TwoJoints(1, 0);
    const std::vector<math::Mat4> w = asset::JointWorlds(sk, {});
    ALICE_REQUIRE(w.size() == 2);
    ALICE_CHECK(Near(w[0].TransformPoint({0, 0, 0}), {0, 0, -1}));
    ALICE_CHECK(Near(w[1].TransformPoint({0, 0, 0}), {0, 0, 0}));
}

ALICE_TEST(Skeleton, OverrideRotatesOnlyTheChild) {
    const asset::Skeleton sk = TwoJoints(0, 1);
    const std::vector<math::Vec4> rot = {
        {0.0f, 0.0f, 0.0f, 0.0f},             // 0: 덮어쓰지 않음 → 부모는 Y 90° 유지
        {kHalfSqrt2, 0.0f, 0.0f, kHalfSqrt2}, // 1: X축 90°
    };
    const std::vector<math::Mat4> w = asset::JointWorlds(sk, rot);
    ALICE_REQUIRE(w.size() == 2);

    // 부모는 그대로, 자식 원점도 그대로.
    ALICE_CHECK(Near(w[0].TransformDirection({1, 0, 0}), {0, 0, -1}));
    ALICE_CHECK(Near(w[1].TransformPoint({0, 0, 0}), {0, 0, -1}));

    // 자식의 +Y 축이 (부모 공간에서) +Z 로: 자식 +Y 의 월드 방향 = 부모 +Z 의 월드 방향.
    const math::Vec3 childY = w[1].TransformDirection({0, 1, 0});
    ALICE_CHECK(Near(childY, w[0].TransformDirection({0, 0, 1})));
    ALICE_CHECK(Near(childY, {1, 0, 0})); // 부모가 Y 90° 이므로 월드로는 +X
}
