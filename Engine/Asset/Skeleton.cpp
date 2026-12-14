// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Asset/Skeleton.cpp
#include "Asset/Skeleton.h"

namespace alice::asset {
namespace {

math::Mat4 JointLocal(const Skeleton& sk, std::span<const math::Vec4> rot, i32 i) {
    const Joint& j = sk.joints[static_cast<usize>(i)];
    math::Vec4 q = j.r;
    if (static_cast<usize>(i) < rot.size()) {
        const math::Vec4& o = rot[static_cast<usize>(i)];
        if (o.x != 0.0f || o.y != 0.0f || o.z != 0.0f || o.w != 0.0f) q = o;
    }
    return math::Mat4::Scale(j.s) * math::Mat4::RotationQuat(q.x, q.y, q.z, q.w) *
           math::Mat4::Translation(j.t);
}

} // namespace

std::vector<math::Mat4> JointWorlds(const Skeleton& sk, std::span<const math::Vec4> rotationOverride) {
    const i32 count = static_cast<i32>(sk.joints.size());
    std::vector<math::Mat4> worlds(static_cast<usize>(count));
    std::vector<char> done(static_cast<usize>(count), 0);  // 월드가 이미 확정된 관절
    std::vector<char> onPath(static_cast<usize>(count), 0); // 지금 쌓는 사슬 위에 있는 관절
    std::vector<i32> stack;

    for (i32 i = 0; i < count; ++i) {
        if (done[static_cast<usize>(i)]) continue;

        // i 에서 부모 쪽으로, 이미 확정된 관절이나 루트를 만날 때까지 명시 스택에 쌓는다.
        stack.clear();
        bool cyclic = false;
        i32 p = i;
        while (p >= 0 && p < count && !done[static_cast<usize>(p)]) {
            if (onPath[static_cast<usize>(p)]) { cyclic = true; break; }
            onPath[static_cast<usize>(p)] = 1;
            stack.push_back(p);
            p = sk.joints[static_cast<usize>(p)].parent;
        }
        for (i32 k : stack) onPath[static_cast<usize>(k)] = 0;

        usize top = stack.size(); // stack[0..top) 을 부모월드 위에 차례로 쌓는다
        if (cyclic) {
            // p 는 이미 스택에 있다: stack[pos..] 가 순환 고리. 고리의 관절은 지역 행렬만 쓴다.
            usize pos = 0;
            while (stack[pos] != p) ++pos;
            for (usize n = pos; n < stack.size(); ++n) {
                const i32 k = stack[n];
                worlds[static_cast<usize>(k)] = JointLocal(sk, rotationOverride, k);
                done[static_cast<usize>(k)] = 1;
            }
            top = pos; // 고리 밖 자손(stack[0..pos))은 고리 관절 p 아래에 이어 붙인다
        }

        // 스택 위(가장 위 조상)부터 내려오며 월드 = 지역 × 부모월드.
        math::Mat4 parentWorld = (p >= 0 && p < count) ? worlds[static_cast<usize>(p)]
                                                        : math::Mat4::Identity();
        for (usize n = top; n > 0; --n) {
            const i32 j = stack[n - 1];
            parentWorld = JointLocal(sk, rotationOverride, j) * parentWorld;
            worlds[static_cast<usize>(j)] = parentWorld;
            done[static_cast<usize>(j)] = 1;
        }
    }
    return worlds;
}

} // namespace alice::asset
