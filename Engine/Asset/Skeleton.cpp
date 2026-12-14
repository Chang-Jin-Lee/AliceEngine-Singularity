// SPDX-License-Identifier: MIT
#include "Skeleton.h"

#include "Foundation/Math.h"

namespace alice::asset {

// 지역(로컬) 행렬: Scale·RotationQuat(r)·Translation(t), 행벡터 convention.
// (glTF는 열 우선·열벡터이므로 glTF 배열을 그대로 읽은 것이 곧 이 행렬이다.)
math::Mat4 JointLocal(const Joint& j, std::span<const math::Vec4> override, i32 i)
{
    math::Vec4 q = j.r;
    if (!override.empty()) {
        const math::Vec4 o = override[i];
        // w==0 && xyz==0 -> identity marker: 关节의 r을 덮어쓰지 않음
        if (o.w != 0.0f || o.x != 0.0f || o.y != 0.0f || o.z != 0.0f) {
            q = o;
        }
    }
    // 행벡터·행우진: M = S·R·T (점 변환 p' = p × M)
    return math::Scale(j.s) × math::RotationQuat(q) × math::Translation(j.t);
}

std::vector<math::Mat4> JointWorlds(const Skeleton& sk, std::span<const math::Vec4> rotationOverride)
{
    const i32 count = static_cast<i32>(sk.joints.size());
    std::vector<math::Mat4> worlds(count);
    std::vector<char> onPath(count, 0);   // 사슬 순환(순환) 검치용 명시 스택 marker
    std::vector<i32> stack;               // 부모 사슬 명시 스택 — 재귀 없음

    for (i32 i = 0; i < count; ++i) {
        stack.clear();
        bool cyclic = false;
        i32 p = sk.joints[i].parent;
        stack.push_back(i);
        onPath[i] = 1;

        // 关节 i의 부모 사슬을 명시 스택으로 올린다(자식이 부모보다 뒤에 와도 맞음).
        while (p >= 0 && !cyclic) {
            if (onPath[p]) { cyclic = true; break; } // 순환: p가 이미 사슬(스택)에 있음
            stack.push_back(p);
            onPath[p] = 1;
            p = sk.joints[p].parent;
        }

        // 사슬을 루트(栈의 마지막) থেকে 아래(스택의 앞, 关节 i)로 역순으로 계산:
        //  世界 = 지역 × 부모 地域(월드).  루트의 부모 地域(월드) = identity.
        math::Mat4 acc = math::Mat4::identity(); // 확신 없음 — identity API에 맞춰 조정
        for (std::size_t k = stack.size(); k > 0; --k) {
            const i32 j = stack[k - 1];
            const math::Mat4 local = JointLocal(sk.joints[j], rotationOverride, j);
            const math::Mat4 world = local × acc;  // 행벡터: 지역 × 부모 地域(월드)
            worlds[j] = world;
            acc = world;
        }

        // 스택上的关节 marker를 해제한다.
        for (i32 idx : stack) onPath[idx] = 0;

        if (cyclic) {
            // 순환이면 그 关节은 地域(로컬) 행렬만 쓴다.
            // (정확한 순환 의미는 규약이 애매 — 아래는 "사슬을 닫은 关节(백에지 关节)"의 地域만이라는 규칙.)
            const i32 back = stack.front();
            worlds[back] = JointLocal(sk.joints[back], rotationOverride, back);
            for (i32 idx : stack) onPath[idx] = 0;
            continue;
        }
    }
    return worlds;
}

} // namespace alice::asset
