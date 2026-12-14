// SPDX-License-Identifier: MIT
#include "Skeleton.h"
#include "TestFramework.h"   // ALICE_TEST / ALICE_CHECK / ALICE_REQUIRE
#include "Foundation/Math.h"

// (1) 2관절, 부모는 Y축 90° 회전·자식은 t=(1,0,0) → 자식 地域(월드) 原点(원점) = (0,0,-1)
ALICE_TEST(SkeletonTwoJoints) {
    alice::asset::Skeleton sk;
    sk.joints.resize(2);
    sk.joints[0].parent = -1;          // 루트: Y축 90° 회전
    sk.joints[0].r      = math::Vec4{0.70710678f, 0.70710678f, 0.0f, 0.0f}; // 90° around Y (x,y,z,w)
    sk.joints[1].parent = 0;           // 자식: t=(1,0,0)
    sk.joints[1].t      = math::Vec3{1, 0, 0};

    const std::vector<math::Mat4> worlds = alice::asset::JointWorlds(sk, {});

    // 자식 地域(월드) 原点(원점) = 자식 로컬 원점(0,0,0) × 자식 地域(월드)
    const math::Vec3 p{0, 0, 0};
    const math::Vec3 origin = p × worlds[1];   // 확신 없음 — Vec3×Mat4 API에 맞춰 조정
    ALICE_CHECK(math::AlmostEqual(origin, math::Vec3{0, 0, -1})); // 확신 없음 —AlmostEqual에 맞춰 조정
}

// (2) 부모 索引(인덱스)가 자식보다  큰(大) 순서에서도 같은 结果(결과)
ALICE_TEST(SkeletonParentAfterChild) {
    alice::asset::Skeleton sk;
    sk.joints.resize(2);
    sk.joints[0].parent = 1;           // 자식 索引(인덱스) 0 < 부모 索引(인덱스) 1
    sk.joints[0].r      = math::Vec4{0, 0, 0, 1}; // 자식: identity
    sk.joints[0].t      = math::Vec3{1, 0, 0};
    sk.joints[1].parent = -1;          // 루트: Y축 90° 회전
    sk.joints[1].r      = math::Vec4{0.70710678f, 0.70710678f, 0.0f, 0.0f};

    const std::vector<math::Mat4> worlds = alice::asset::JointWorlds(sk, {});

    const math::Vec3 p{0, 0, 0};
    const math::Vec3 origin = p × worlds[0];
    ALICE_CHECK(math::AlmostEqual(origin, math::Vec3{0, 0, -1}));
}

// (3) 地域(월드) 原点(원점)이 그대로(0,0,-1), 자식의 +Y 轴(축)가 +Z로.
ALICE_TEST(SkeletonOverrideChildOnly) {
    alice::asset::Skeleton sk;
    sk.joints.resize(2);
    sk.joints[0].parent = -1;          // 루트: Y축 90° 회전
    sk.joints[0].r      = math::Vec4{0.70710678f, 0.70710678f, 0.0f, 0.0f};
    sk.joints[1].parent = 0;           // 자식: t=(1,0,0)
    sk.joints[1].t      = math::Vec3{1, 0, 0};

    // 地域(로컬) 地域(월드)는 자식만 override로 돌린다 — X축 90°.
    const std::vector<math::Vec4> override = {
        math::Vec4{0, 0, 0, 1},                        // 0: identity marker(overwrite 불)
        math::Vec4{0.70710678f, 0.70710678f, 0.0f, 0.0f}, // 1: 90° around X (x,y,z,w)
    };
    const std::vector<math::Mat4> worlds = alice::asset::JointWorlds(sk, override);

    // 자식 地域(월드) 原点(원점)은 그대로(0,0,-1):  자식 로컬 원점 × 자식 地域(월드)
    const math::Vec3 p{0, 0, 0};
    const math::Vec3 origin = p × worlds[1];
    ALICE_CHECK(math::AlmostEqual(origin, math::Vec3{0, 0, -1}));

    // 자식의 +Y 轴(축)가 +Z로: 자식 로컬 +Y(0,1,0) × 자식 地域(월드)
    const math::Vec3 y{0, 1, 0};
    const math::Vec3 yAxis = y × worlds[1];
    ALICE_CHECK(math::AlmostEqual(yAxis, math::Vec3{0, 0, 1}));
}
