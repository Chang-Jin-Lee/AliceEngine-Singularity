// SPDX-License-Identifier: MIT
// `alice asset <파일>` — glTF/VRM 모델을 읽어 요약한다. 화면 없이 "이 캐릭터가 엔진에 들어오는가" 를 확인한다.
//
//   alice asset Games/PuddingBrake/Assets/characters/guest.vrm
//   alice asset D:/MyArt/Server.vrm --json
#include "Commands.h"

#include "Asset/Gltf.h"
#include "Foundation/StringUtil.h"

namespace alice::cli {

int RunAsset(const Args& args) {
    if (args.Positional().empty()) {
        PrintError("모델 파일을 주십시오. 예) alice asset Games/PuddingBrake/Assets/characters/guest.vrm");
        return 2;
    }
    const std::string path = args.Positional().front();
    auto r = asset::LoadModel(path);
    if (!r) {
        PrintLine(r.Error().ToPretty());
        PrintJson("{\"ok\":false,\"error\":" + JsonQuote(r.Error().code) + "}");
        return 1;
    }
    const asset::Model& m = r.Value();
    usize textured = 0, mask = 0, blend = 0;
    for (const asset::ModelMaterial& mat : m.materials) {
        textured += mat.image >= 0 ? 1 : 0;
        mask += mat.alpha == asset::AlphaMode::Mask ? 1 : 0;
        blend += mat.alpha == asset::AlphaMode::Blend ? 1 : 0;
    }
    const char* kind = m.vrm == 2 ? "VRM 1.0" : m.vrm == 1 ? "VRM 0.x" : "glTF";
    const f64 height = static_cast<f64>(m.boundsMax.y - m.boundsMin.y);
    PrintLine(Fmt("{} '{}': 삼각형 {} · 조각 {} · 재질 {}(텍스처 {}, 마스크 {}, 반투명 {}) · 이미지 {}", kind, m.title,
                  static_cast<u64>(m.triangleCount), static_cast<u64>(m.primitives.size()),
                  static_cast<u64>(m.materials.size()), static_cast<u64>(textured), static_cast<u64>(mask),
                  static_cast<u64>(blend), static_cast<u64>(m.images.size())));
    PrintLine(Fmt("크기: 높이 {}m, 폭 {}m, 깊이 {}m (엔진 좌표, 앞 +Z)", height,
                  static_cast<f64>(m.boundsMax.x - m.boundsMin.x), static_cast<f64>(m.boundsMax.z - m.boundsMin.z)));
    PrintJson(Fmt("{\"ok\":true,\"kind\":{},\"title\":{},\"triangles\":{},\"primitives\":{},\"materials\":{},"
                  "\"images\":{},\"height\":{}}",
                  JsonQuote(kind), JsonQuote(m.title), static_cast<u64>(m.triangleCount),
                  static_cast<u64>(m.primitives.size()), static_cast<u64>(m.materials.size()),
                  static_cast<u64>(m.images.size()), height));
    return 0;
}

} // namespace alice::cli
