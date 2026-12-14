// SPDX-License-Identifier: MIT
// 런타임 스켈레톤 — 관절 월드 계산(반복문).
#include "TestFramework.h"

#include "Asset/Gltf.h"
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

math::Vec3 Pos(const asset::ModelVertex& v) { return {v.px, v.py, v.pz}; }
math::Vec3 Nrm(const asset::ModelVertex& v) { return {v.nx, v.ny, v.nz}; }

/// 손으로 만든 스킨 모델(GLB 없음).
///   관절 0 = 루트(원점), 관절 1 = 자식(t = (2,0,0)). 역바인드 = 바인드 월드의 역(이동만).
///   프리미티브 0 = 스킨: 정점 (1,1,0), 법선 (0,1,0), 자식 가중치 childWeight 하나.
///   프리미티브 1 = 비스킨: 구운 정점 (5,6,7) 하나.
/// vertices 는 로더가 팔 내리기 없이 구웠을 값(바인드 정점 + 거울)으로 채운다.
asset::Model SkinnedModel(int vrm, float childWeight = 1.0f) {
    asset::Model m;
    m.vrm = vrm;
    m.skeleton.joints.resize(2);
    m.skeleton.joints[1].parent = 0;
    m.skeleton.joints[1].t = {2, 0, 0};
    m.skeleton.joints[1].inverseBind = math::Mat4::Translation({-2, 0, 0});

    asset::ModelPrimitive skinned;
    skinned.skin = 0;
    asset::ModelVertex b;
    b.px = 1; b.py = 1; b.pz = 0;
    b.nx = 0; b.ny = 1; b.nz = 0;
    b.u = 0.25f; b.v = 0.75f;
    skinned.bindVertices = {b};
    skinned.joints4 = {1, 0, 0, 0};
    skinned.weights4 = {childWeight, 0, 0, 0};
    asset::ModelVertex baked = b;
    if (vrm == 1) baked.pz = -baked.pz; else baked.px = -baked.px;   // (1,1,0) → 거울
    skinned.vertices = {baked};
    skinned.indices = {0, 0, 0};

    asset::ModelPrimitive rigid;
    asset::ModelVertex r;
    r.px = 5; r.py = 6; r.pz = 7;
    rigid.vertices = {r};
    rigid.indices = {0, 0, 0};

    m.primitives = {skinned, rigid};
    return m;
}

/// 자식 관절만 Z축 90°.
std::vector<math::Vec4> ChildZ90() {
    return {{0, 0, 0, 0}, {0.0f, 0.0f, kHalfSqrt2, kHalfSqrt2}};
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

// ── MON-09 S3: 포즈로 다시 스키닝(거울은 마지막) ─────────────────────────────
// 자식 관절 (2,0,0) 기준 정점 오프셋 (-1,1,0) 을 Z 90° 돌리면 (-1,-1,0) → glTF 위치 (1,-1,0).
// 법선 (0,1,0) → (-1,0,0). 그 뒤 거울.

ALICE_TEST(Skeleton, SkinPoseChildZ90MirrorsXForGltf) {
    const asset::Model m = SkinnedModel(0);
    std::vector<std::vector<asset::ModelVertex>> out;
    asset::SkinPose(m, ChildZ90(), out);
    ALICE_REQUIRE(out.size() == 2);
    ALICE_REQUIRE(out[0].size() == 1);
    ALICE_CHECK(Near(Pos(out[0][0]), {-1, -1, 0}));   // x 거울
    ALICE_CHECK(Near(Nrm(out[0][0]), {1, 0, 0}));
    ALICE_CHECK(out[0][0].u == 0.25f && out[0][0].v == 0.75f);
}

ALICE_TEST(Skeleton, SkinPoseChildZ90MirrorsZForVrm0) {
    const asset::Model m = SkinnedModel(1);   // vrm == 1 = VRM 0.x
    std::vector<std::vector<asset::ModelVertex>> out;
    asset::SkinPose(m, ChildZ90(), out);
    ALICE_REQUIRE(out.size() == 2);
    ALICE_REQUIRE(out[0].size() == 1);
    ALICE_CHECK(Near(Pos(out[0][0]), {1, -1, 0}));    // z 거울(z = 0 이라 그대로)
    ALICE_CHECK(Near(Nrm(out[0][0]), {-1, 0, 0}));
}

ALICE_TEST(Skeleton, SkinPoseNormalizesWeights) {
    // 가중치 합이 1 이 아니어도(0.5) 위치는 같다: Σ w·p / Σw.
    const asset::Model m = SkinnedModel(0, 0.5f);
    std::vector<std::vector<asset::ModelVertex>> out;
    asset::SkinPose(m, ChildZ90(), out);
    ALICE_REQUIRE(out.size() == 2 && out[0].size() == 1);
    ALICE_CHECK(Near(Pos(out[0][0]), {-1, -1, 0}));
    ALICE_CHECK(Near(Nrm(out[0][0]), {1, 0, 0}));
}

ALICE_TEST(Skeleton, SkinPoseWithoutOverrideEqualsBindPose) {
    for (int vrm : {0, 1, 2}) {
        const asset::Model m = SkinnedModel(vrm);
        std::vector<std::vector<asset::ModelVertex>> out;
        asset::SkinPose(m, {}, out);
        ALICE_REQUIRE(out.size() == m.primitives.size());
        for (usize pi = 0; pi < out.size(); ++pi) {
            const auto& want = m.primitives[pi].vertices;
            ALICE_REQUIRE(out[pi].size() == want.size());
            for (usize i = 0; i < want.size(); ++i) {
                ALICE_CHECK(Near(Pos(out[pi][i]), Pos(want[i]), 1e-4f));
                ALICE_CHECK(Near(Nrm(out[pi][i]), Nrm(want[i]), 1e-4f));
            }
        }
    }
}

ALICE_TEST(Skeleton, SkinPoseCopiesUnskinnedPrimitive) {
    const asset::Model m = SkinnedModel(0);
    std::vector<std::vector<asset::ModelVertex>> out;
    asset::SkinPose(m, ChildZ90(), out);   // 포즈가 있어도 비스킨은 구운 그대로
    ALICE_REQUIRE(out.size() == 2 && out[1].size() == 1);
    ALICE_CHECK(Near(Pos(out[1][0]), {5, 6, 7}));
}
