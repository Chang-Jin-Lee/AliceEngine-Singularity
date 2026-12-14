// SPDX-License-Identifier: MIT
// glTF/VRM 로더 — 테스트 안에서 GLB 를 직접 만들어 읽는다(개인·외부 파일에 기대지 않는다).
#include "TestFramework.h"

#include "Asset/Gltf.h"
#include "Foundation/StringUtil.h"

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using namespace alice;

namespace {

void Put32(std::vector<u8>& b, u32 v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<u8>(v >> (8 * i)));
}

/// JSON + BIN 으로 GLB 바이트를 만든다(청크는 4바이트 정렬).
std::vector<u8> MakeGlb(std::string json, std::vector<u8> bin) {
    while (json.size() % 4) json += ' ';
    while (bin.size() % 4) bin.push_back(0);
    std::vector<u8> out;
    Put32(out, 0x46546C67);
    Put32(out, 2);
    Put32(out, static_cast<u32>(12 + 8 + json.size() + (bin.empty() ? 0 : 8 + bin.size())));
    Put32(out, static_cast<u32>(json.size()));
    Put32(out, 0x4E4F534A);
    out.insert(out.end(), json.begin(), json.end());
    if (!bin.empty()) {
        Put32(out, static_cast<u32>(bin.size()));
        Put32(out, 0x004E4942);
        out.insert(out.end(), bin.begin(), bin.end());
    }
    return out;
}

void PutF(std::vector<u8>& b, float f) {
    u32 v;
    std::memcpy(&v, &f, 4);
    Put32(b, v);
}

/// 앞(+Z)을 향한 삼각형 하나: (0,0,0) (1,0,0) (0,1,0), 법선 +Z. 인덱스는 u16.
std::vector<u8> TriangleBin() {
    std::vector<u8> bin;
    for (float f : {0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f}) PutF(bin, f);   // 0..35 POSITION
    for (int i = 0; i < 3; ++i) for (float f : {0.f, 0.f, 1.f}) PutF(bin, f);     // 36..71 NORMAL
    for (u16 i : {u16{0}, u16{1}, u16{2}}) { bin.push_back(static_cast<u8>(i)); bin.push_back(0); }   // 72..77 u16
    return bin;
}

std::string TriangleJson(const std::string& extensions = "", const std::string& nodeExtra = "") {
    return R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
           R"("nodes":[{"mesh":0)" + nodeExtra + R"(}],)"
           R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1},"indices":2,"material":0}]}],)"
           R"("materials":[{"name":"Red","pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]},"alphaMode":"MASK","alphaCutoff":0.3}],)"
           R"("buffers":[{"byteLength":80}],)"
           R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":36},)"
           R"({"buffer":0,"byteOffset":72,"byteLength":6}],)"
           R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},)"
           R"({"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},)"
           R"({"bufferView":2,"componentType":5123,"count":3,"type":"SCALAR"}])" +
           extensions + "}";
}

std::vector<u8> Triangle(const std::string& extensions = "", const std::string& nodeExtra = "") {
    return MakeGlb(TriangleJson(extensions, nodeExtra), TriangleBin());
}

/// 삼각형 JSON 의 한 군데를 바꿔 GLB 를 만든다(길이가 바뀌어도 머리글이 맞게).
std::vector<u8> TriangleEdited(const std::string& from, const std::string& to) {
    std::string json = TriangleJson();
    const usize at = json.find(from);
    ALICE_ASSERT(at != std::string::npos, "fixture");
    json.replace(at, from.size(), to);
    return MakeGlb(json, TriangleBin());
}

bool Near(float a, float b) { return std::fabs(a - b) < 1e-5f; }

/// 스킨 삼각형: TriangleBin + JOINTS_0(u8, 80..91, 전부 관절 0) + WEIGHTS_0(float, 92..139, 전부 (1,0,0,0)).
/// 노드 0 = 메시(skin 0), 노드 1 = 관절 0(+Y 로 1), 노드 2 = 관절 1(노드 1 의 자식, joint2 로 바꿔 끼운다).
/// VRM 1.0 휴머노이드: hips → 노드 1, spine → 노드 2.
std::vector<u8> SkinnedTriangle(const std::string& joint2 = R"({"rotation":[0,0.70710678,0,0.70710678]})") {
    std::vector<u8> bin = TriangleBin();
    while (bin.size() < 80) bin.push_back(0);
    for (int i = 0; i < 3; ++i) for (u8 j : {u8{0}, u8{0}, u8{0}, u8{0}}) bin.push_back(j);
    for (int i = 0; i < 3; ++i) for (float f : {1.f, 0.f, 0.f, 0.f}) PutF(bin, f);
    const std::string json =
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],)"
        R"("nodes":[{"mesh":0,"skin":0},{"translation":[0,1,0],"children":[2]},)" + joint2 + R"(],)"
        R"("skins":[{"joints":[1,2]}],)"
        R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"JOINTS_0":3,"WEIGHTS_0":4},"indices":2}]}],)"
        R"("buffers":[{"byteLength":140}],)"
        R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":36},)"
        R"({"buffer":0,"byteOffset":72,"byteLength":6},{"buffer":0,"byteOffset":80,"byteLength":12},)"
        R"({"buffer":0,"byteOffset":92,"byteLength":48}],)"
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},)"
        R"({"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},)"
        R"({"bufferView":2,"componentType":5123,"count":3,"type":"SCALAR"},)"
        R"({"bufferView":3,"componentType":5121,"count":3,"type":"VEC4"},)"
        R"({"bufferView":4,"componentType":5126,"count":3,"type":"VEC4"}],)"
        R"("extensions":{"VRMC_vrm":{"meta":{"name":"S"},"humanoid":{"humanBones":{"hips":{"node":1},"spine":{"node":2}}}}}})";
    return MakeGlb(json, bin);
}

} // namespace

ALICE_TEST(Gltf, ReadsTriangleMaterialAndU16Indices) {
    const auto glb = Triangle();
    auto r = asset::ParseGlb(glb, "tri.glb");
    ALICE_REQUIRE_MSG(r.IsOk(), r.IsOk() ? std::string() : r.Error().ToPretty());
    const asset::Model& m = r.Value();
    ALICE_REQUIRE(static_cast<u64>(m.primitives.size()) == 1u);
    ALICE_CHECK_EQ(m.triangleCount, 1u);
    ALICE_CHECK_EQ(m.vrm, 0);
    ALICE_REQUIRE(static_cast<u64>(m.materials.size()) == 1u);
    ALICE_CHECK(m.materials[0].alpha == asset::AlphaMode::Mask);
    ALICE_CHECK(Near(m.materials[0].alphaCutoff, 0.3f));
    ALICE_CHECK(Near(m.materials[0].baseColor.x, 1) && Near(m.materials[0].baseColor.y, 0));
}

ALICE_TEST(Gltf, MirrorsXAndKeepsFrontFacingPlusZ) {
    // glTF(오른손)의 +X 정점은 엔진(왼손)에서 -X 가 된다. 앞(법선 +Z)은 그대로 +Z.
    auto r = asset::ParseGlb(Triangle(), "tri.glb");
    ALICE_REQUIRE(r.IsOk());
    const auto& v = r.Value().primitives[0].vertices;
    ALICE_CHECK(Near(v[1].px, -1) && Near(v[1].py, 0) && Near(v[1].pz, 0));
    ALICE_CHECK(Near(v[0].nz, 1));
    // 거울이므로 감김을 뒤집는다: 0,1,2 → 0,2,1
    const auto& idx = r.Value().primitives[0].indices;
    ALICE_CHECK(idx[0] == 0 && idx[1] == 2 && idx[2] == 1);
}

ALICE_TEST(Gltf, Vrm0FlipsZSoTheFrontFacesPlusZ) {
    // VRM 0.x 는 앞이 -Z 로 저장된다. -Z 를 향한 삼각형이 엔진에서 +Z 를 향해야 한다.
    auto glb = Triangle(R"(,"extensions":{"VRM":{"meta":{"title":"Sample"}}})");
    // 법선을 -Z 로 바꾼다(36..71 의 z 성분)
    auto r0 = asset::ParseGlb(glb, "a.vrm");
    ALICE_REQUIRE(r0.IsOk());
    ALICE_CHECK_EQ(r0.Value().vrm, 1);
    ALICE_CHECK(r0.Value().title == "Sample");
    const auto& v = r0.Value().primitives[0].vertices;
    ALICE_CHECK(Near(v[1].px, 1));     // X 는 그대로
    ALICE_CHECK(Near(v[0].nz, -1));    // 저장된 +Z 법선은 뒤집혀 -Z (= 저장된 -Z 앞이 +Z 로 온다)
}

ALICE_TEST(Gltf, NodeTranslationIsApplied) {
    auto r = asset::ParseGlb(Triangle("", R"(,"translation":[0,2,0])"), "t.glb");
    ALICE_REQUIRE(r.IsOk());
    ALICE_CHECK(Near(r.Value().primitives[0].vertices[2].py, 3));
    ALICE_CHECK(Near(r.Value().boundsMin.y, 2) && Near(r.Value().boundsMax.y, 3));
}

ALICE_TEST(Gltf, NotAGlbHasCodeAndHint) {
    const std::vector<u8> junk = {'n', 'o', 't', ' ', 'g', 'l', 'b', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    auto r = asset::ParseGlb(junk, "junk.vrm");
    ALICE_REQUIRE(!r.IsOk());
    ALICE_CHECK(r.Error().code == "asset.gltf.not_glb");
    ALICE_CHECK(!r.Error().hint.empty());
}

ALICE_TEST(Gltf, TruncatedFileIsRejected) {
    auto glb = Triangle();
    glb.resize(glb.size() - 10);
    auto r = asset::ParseGlb(glb, "cut.glb");
    ALICE_REQUIRE(!r.IsOk());
    ALICE_CHECK(r.Error().code == "asset.gltf.truncated");
}

ALICE_TEST(Gltf, AccessorPastBufferViewIsRejected) {
    // 위치 접근자의 count 를 4 로 부풀린다 → bufferView(36바이트) 끝을 넘는다.
    auto glb = Triangle();
    std::string s(glb.begin(), glb.end());
    const usize at = s.find(R"("componentType":5126,"count":3,"type":"VEC3"})");
    ALICE_REQUIRE(at != std::string::npos);
    s[at + std::string(R"("componentType":5126,"count":)").size()] = '4';
    auto r = asset::ParseGlb(std::vector<u8>(s.begin(), s.end()), "big.glb");
    ALICE_REQUIRE(!r.IsOk());
    ALICE_CHECK(r.Error().code == "asset.gltf.accessor");
}

ALICE_TEST(Gltf, OutOfRangeIndexIsRejected) {
    auto glb = Triangle();
    // 인덱스 버퍼(BIN 72..77)의 첫 값을 9 로. BIN 은 JSON 청크 뒤에 온다 — 끝에서부터 센다(80바이트 BIN).
    glb[glb.size() - 80 + 72] = 9;
    auto r = asset::ParseGlb(glb, "idx.glb");
    ALICE_REQUIRE(!r.IsOk());
    ALICE_CHECK(r.Error().code == "asset.gltf.accessor");
}

// ── 리뷰(PR #9)에서 재현된 결함들 ─────────────────────────────────────────────

ALICE_TEST(Gltf, ExtraTopLevelKeysStillLoad) {
    // JSON 루트를 비-const 로 읽으면 없는 키("skins")가 끼워지며 벡터가 재할당되고,
    // 먼저 받아 둔 nodes/meshes 참조가 허공을 가리켰다. 키 개수(용량)에 따라 나타나므로 여러 개수로 본다.
    for (int extra = 0; extra < 40; ++extra) {
        std::string ext;
        for (int k = 0; k < extra; ++k) ext += ",\"x" + std::to_string(k) + "\":0";
        auto r = asset::ParseGlb(Triangle(ext), "keys.glb");
        ALICE_REQUIRE_MSG(r.IsOk(), Fmt("extra={} : {}", extra, r.IsOk() ? std::string() : r.Error().ToPretty()));
        ALICE_CHECK_EQ(r.Value().triangleCount, 1u);
    }
}

ALICE_TEST(Gltf, HugeAccessorCountIsRejectedNotOverflowed) {
    // (count-1)*stride 가 넘쳐 경계 검사를 통과하던 값. 이제 곱하기 전에 나눗셈으로 거른다.
    auto r = asset::ParseGlb(TriangleEdited(R"("bufferView":0,"componentType":5126,"count":3)",
                                            R"("bufferView":0,"componentType":5126,"count":6148914691236517206)"), "ovf.glb");
    ALICE_REQUIRE(!r.IsOk());
    ALICE_CHECK(r.Error().code == "asset.gltf.accessor");
    auto neg = asset::ParseGlb(TriangleEdited(R"("bufferView":0,"componentType":5126,"count":3)",
                                              R"("bufferView":0,"componentType":5126,"count":-1)"), "neg.glb");
    ALICE_REQUIRE(!neg.IsOk());
    ALICE_CHECK(neg.Error().code == "asset.gltf.accessor");
}

ALICE_TEST(Gltf, AttributeCountMismatchIsRejected) {
    // NORMAL 이 POSITION 보다 적다 — 예전엔 조용히 (0,1,0) 으로 채웠고, JOINTS/WEIGHTS 는 범위 밖을 읽었다.
    auto r = asset::ParseGlb(TriangleEdited(R"("bufferView":1,"componentType":5126,"count":3)",
                                            R"("bufferView":1,"componentType":5126,"count":2)"), "nrm.glb");
    ALICE_REQUIRE(!r.IsOk());
    ALICE_CHECK(r.Error().code == "asset.gltf.accessor");
}

ALICE_TEST(Gltf, BadByteStrideIsRejected) {
    auto r = asset::ParseGlb(TriangleEdited(R"("byteOffset":0,"byteLength":36})", R"("byteOffset":0,"byteLength":36,"byteStride":13})"),
                             "stride.glb");
    ALICE_REQUIRE(!r.IsOk());
    ALICE_CHECK(r.Error().code == "asset.gltf.accessor");
}

ALICE_TEST(Gltf, DeepNodeChainDoesNotOverflowTheStack) {
    // 노드 i 의 자식이 i+1 인 20만 단 사슬. 재귀로 월드 행렬을 구하면 스택이 넘친다.
    constexpr int kDepth = 200000;
    std::string nodes = "[";
    for (int i = 0; i < kDepth; ++i) {
        if (i) nodes += ',';
        nodes += i + 1 < kDepth ? "{\"translation\":[0,0.00001,0],\"children\":[" + std::to_string(i + 1) + "]}" : "{\"mesh\":0}";
    }
    nodes += "]";
    auto r = asset::ParseGlb(TriangleEdited(R"("nodes":[{"mesh":0}])", "\"nodes\":" + nodes), "deep.glb");
    ALICE_REQUIRE_MSG(r.IsOk(), r.IsOk() ? std::string() : r.Error().ToPretty());
    // 조상 199999 개가 각각 0.00001 씩 올렸다 → 약 2.0
    ALICE_CHECK(std::fabs(r.Value().primitives[0].vertices[0].py - 2.0f) < 0.01f);
}

ALICE_TEST(Gltf, ParentRotationAppliesAfterChildTranslation) {
    // 행벡터: 월드 = 지역 × 부모. 자식이 +X 로 1 옮기고, 부모가 Y 축 90° 돈다(오른손: +X → -Z).
    // 정점 (1,0,0) → 자식 (2,0,0) → 부모 (0,0,-2) → 엔진(X 거울) (0,0,-2). 순서가 바뀌면 (-1,0,-1).
    auto r = asset::ParseGlb(TriangleEdited(R"("nodes":[{"mesh":0}])",
                                            R"("nodes":[{"rotation":[0,0.70710678,0,0.70710678],"children":[1]},{"mesh":0,"translation":[1,0,0]}])"),
                             "order.glb");
    ALICE_REQUIRE_MSG(r.IsOk(), r.IsOk() ? std::string() : r.Error().ToPretty());
    const auto& v = r.Value().primitives[0].vertices[1];
    ALICE_CHECK(Near(v.px, 0) && Near(v.py, 0) && Near(v.pz, -2));
}

ALICE_TEST(Gltf, MirroredNodeKeepsOriginalWinding) {
    // 노드가 이미 거울(scale -1)이면 명세상 감김이 뒤집혀 있다 — 우리 X 거울과 상쇄되므로 바꾸지 않는다.
    auto r = asset::ParseGlb(Triangle("", R"(,"scale":[-1,1,1])"), "mirror.glb");
    ALICE_REQUIRE(r.IsOk());
    const auto& idx = r.Value().primitives[0].indices;
    ALICE_CHECK(idx[0] == 0 && idx[1] == 1 && idx[2] == 2);
}

// ── MON-09 S2: 스킨 메시는 바인드 공간 정보를 함께 보관한다 ─────────────────────

ALICE_TEST(Gltf, UnskinnedTriangleHasNoSkeleton) {
    auto r = asset::ParseGlb(Triangle(), "tri.glb");
    ALICE_REQUIRE(r.IsOk());
    ALICE_CHECK(r.Value().skeleton.joints.empty());
    ALICE_CHECK(r.Value().skeleton.humanoid.empty());
    const auto& p = r.Value().primitives[0];
    ALICE_CHECK_EQ(p.skin, -1);
    ALICE_CHECK(p.joints4.empty() && p.weights4.empty() && p.bindVertices.empty());
}

ALICE_TEST(Gltf, SkinnedMeshKeepsBindSpaceAndSkeleton) {
    auto r = asset::ParseGlb(SkinnedTriangle(), "skin.vrm");
    ALICE_REQUIRE_MSG(r.IsOk(), r.IsOk() ? std::string() : r.Error().ToPretty());
    const asset::Model& m = r.Value();
    ALICE_CHECK_EQ(m.vrm, 2);

    // 스켈레톤: skins[0] 의 관절 순서, 부모는 관절 인덱스, TRS 는 파일 값.
    ALICE_REQUIRE(static_cast<u64>(m.skeleton.joints.size()) == 2u);
    ALICE_CHECK_EQ(m.skeleton.joints[0].parent, -1);
    ALICE_CHECK_EQ(m.skeleton.joints[1].parent, 0);
    ALICE_CHECK(Near(m.skeleton.joints[0].t.y, 1));
    ALICE_CHECK(Near(m.skeleton.joints[1].r.y, 0.70710678f) && Near(m.skeleton.joints[1].r.w, 0.70710678f));
    ALICE_REQUIRE(m.skeleton.humanoid.count("hips") == 1 && m.skeleton.humanoid.count("spine") == 1);
    ALICE_CHECK_EQ(m.skeleton.humanoid.at("hips"), 0);
    ALICE_CHECK_EQ(m.skeleton.humanoid.at("spine"), 1);

    const auto& p = m.primitives[0];
    ALICE_CHECK_EQ(p.skin, 0);
    ALICE_REQUIRE(static_cast<u64>(p.joints4.size()) == 12u);
    ALICE_REQUIRE(static_cast<u64>(p.weights4.size()) == 12u);
    ALICE_CHECK(p.joints4[4] == 0 && Near(p.weights4[4], 1) && Near(p.weights4[5], 0));
    // 바인드 정점: 거울 전 glTF 공간, 관절 변환 없음.
    ALICE_REQUIRE(static_cast<u64>(p.bindVertices.size()) == 3u);
    ALICE_CHECK(Near(p.bindVertices[1].px, 1) && Near(p.bindVertices[1].py, 0) && Near(p.bindVertices[0].nz, 1));
    // 구운 정점(회귀 금지): 관절 0 이 +Y 로 1 → (1,1,0) → 엔진 X 거울 (-1,1,0).
    ALICE_CHECK(Near(p.vertices[1].px, -1) && Near(p.vertices[1].py, 1) && Near(p.vertices[1].pz, 0));
}

ALICE_TEST(Gltf, SkeletonDecomposesMatrixJoint) {
    // 행벡터 S·R·T: 크기 2, Y 축 90°, 이동 (0,0,3). glTF 열우선 배열 = 엔진 행우선 행렬.
    auto r = asset::ParseGlb(SkinnedTriangle(R"({"matrix":[0,0,-2,0, 0,2,0,0, 2,0,0,0, 0,0,3,1]})"), "mtx.vrm");
    ALICE_REQUIRE_MSG(r.IsOk(), r.IsOk() ? std::string() : r.Error().ToPretty());
    const asset::Joint& jt = r.Value().skeleton.joints[1];
    ALICE_CHECK(Near(jt.t.x, 0) && Near(jt.t.y, 0) && Near(jt.t.z, 3));
    ALICE_CHECK(Near(jt.s.x, 2) && Near(jt.s.y, 2) && Near(jt.s.z, 2));
    ALICE_CHECK(Near(jt.r.x, 0) && Near(jt.r.y, 0.70710678f) && Near(jt.r.z, 0) && Near(jt.r.w, 0.70710678f));
}
