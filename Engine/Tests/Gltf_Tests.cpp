// SPDX-License-Identifier: MIT
// glTF/VRM 로더 — 테스트 안에서 GLB 를 직접 만들어 읽는다(개인·외부 파일에 기대지 않는다).
#include "TestFramework.h"

#include "Asset/Gltf.h"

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

/// 앞(+Z)을 향한 삼각형 하나: (0,0,0) (1,0,0) (0,1,0), 법선 +Z. 인덱스는 u16. extensions 를 끼워 넣을 수 있다.
std::vector<u8> Triangle(const std::string& extensions = "", const std::string& nodeExtra = "") {
    std::vector<u8> bin;
    for (float f : {0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f}) PutF(bin, f);   // 0..35 POSITION
    for (int i = 0; i < 3; ++i) for (float f : {0.f, 0.f, 1.f}) PutF(bin, f);     // 36..71 NORMAL
    for (u16 i : {u16{0}, u16{1}, u16{2}}) { bin.push_back(static_cast<u8>(i)); bin.push_back(0); }   // 72..77 u16
    const std::string json =
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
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
    return MakeGlb(json, bin);
}

bool Near(float a, float b) { return std::fabs(a - b) < 1e-5f; }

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
