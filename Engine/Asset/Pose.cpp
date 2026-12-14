// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Asset/Pose.cpp
//
// 절차 포즈는 표 하나다: (포즈, 뼈, 축, 기준각, 진폭, 주파수, 위상).
// 각도(도) = 기준각 + 진폭 · sin(2π · (주파수 · t + 위상)).
// 한 뼈에 항목이 여럿이면 표 순서대로 적용한다: qDelta = q_n ⊗ … ⊗ q_1 (q_1 이 먼저 돈다).
#include "Asset/Pose.h"

#include <cmath>
#include <string>

namespace alice::asset {
namespace {

using math::Vec4;

enum class Axis { X, Z };

struct Channel {
    std::string_view pose;   // "" = 모든 포즈의 기본(rest) 항목
    std::string_view bone;   // 휴머노이드 뼈 이름
    Axis axis;
    double baseDeg;
    double ampDeg;
    double hz;
    double phase;            // 주기 단위(0.5 = 반대 위상)
};

// glTF/VRM 휴머노이드 규약: 모델 왼쪽 +X, 위 +Y, 앞 +Z. 오른손 규칙.
//   왼팔(+X 방향)을 아래로: Z -70°.  오른팔(-X 방향)을 아래로: Z +70°.
//   다리·내린 팔을 앞으로: X 음수(-Y 를 +Z 쪽으로).  무릎 굽힘(발을 뒤로): X 양수.
constexpr Channel kChannels[] = {
    // rest — 모든 포즈에 들어간다. 반드시 각 뼈의 첫 항목(먼저 돈다).
    {"", "leftUpperArm", Axis::Z, -70.0, 0.0, 0.0, 0.0},
    {"", "rightUpperArm", Axis::Z, 70.0, 0.0, 0.0, 0.0},

    // idle — 숨쉬기 ±2°, 4초 주기.
    {"idle", "spine", Axis::X, 0.0, 2.0, 0.25, 0.0},
    {"idle", "chest", Axis::X, 0.0, 2.0, 0.25, 0.0},

    // walk — 1초 주기. 앞으로 = 진폭 음수(X). 팔은 같은 쪽 다리와 반대 위상.
    {"walk", "leftUpperLeg", Axis::X, 0.0, -25.0, 1.0, 0.0},
    {"walk", "rightUpperLeg", Axis::X, 0.0, -25.0, 1.0, 0.5},
    {"walk", "leftLowerLeg", Axis::X, 20.0, 20.0, 1.0, 0.25},    // 0..40°, 다리가 앞으로 나갈 때 가장 굽는다
    {"walk", "rightLowerLeg", Axis::X, 20.0, 20.0, 1.0, 0.75},
    {"walk", "leftUpperArm", Axis::X, 0.0, -20.0, 1.0, 0.5},
    {"walk", "rightUpperArm", Axis::X, 0.0, -20.0, 1.0, 0.0},

    // wave — 오른팔을 수평 위 30° 까지 들고(rest +70° 위에 -100°), 아래팔을 세워 2Hz 로 흔든다.
    {"wave", "rightUpperArm", Axis::Z, -100.0, 0.0, 0.0, 0.0},
    {"wave", "rightLowerArm", Axis::Z, -60.0, 25.0, 2.0, 0.0},
};

constexpr std::string_view kPoses[] = {"idle", "walk", "wave"};

/// 해밀턴 곱 a ⊗ b (열벡터 기준으로 b 가 먼저 돈다).
Vec4 QuatMul(const Vec4& a, const Vec4& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Vec4 QuatNormalize(const Vec4& q) {
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len < 1e-8f) return {0, 0, 0, 1};
    return {q.x / len, q.y / len, q.z / len, q.w / len};
}

Vec4 AxisAngle(Axis axis, double degrees) {
    const double half = degrees * (3.14159265358979323846 / 180.0) * 0.5;
    const float s = static_cast<float>(std::sin(half));
    const float c = static_cast<float>(std::cos(half));
    return axis == Axis::X ? Vec4{s, 0, 0, c} : Vec4{0, 0, s, c};
}

/// 바인드에서 왼팔이 오른팔보다 -X 쪽이면 -1(앞이 -Z 로 저장된 VRM 0.x), 아니면 +1.
float Handedness(const Skeleton& skeleton) {
    const auto left = skeleton.humanoid.find("leftUpperArm");
    const auto right = skeleton.humanoid.find("rightUpperArm");
    if (left == skeleton.humanoid.end() || right == skeleton.humanoid.end()) return 1.0f;
    const usize n = skeleton.joints.size();
    const i32 l = left->second, r = right->second;
    if (l < 0 || r < 0 || static_cast<usize>(l) >= n || static_cast<usize>(r) >= n) return 1.0f;
    const std::vector<math::Mat4> world = JointWorlds(skeleton, {});
    const float lx = world[static_cast<usize>(l)].TransformPoint({0, 0, 0}).x;
    const float rx = world[static_cast<usize>(r)].TransformPoint({0, 0, 0}).x;
    return lx < rx ? -1.0f : 1.0f;
}

} // namespace

std::vector<math::Vec4> ProceduralPose(const Skeleton& skeleton, std::string_view name, double t) {
    bool known = false;
    for (std::string_view p : kPoses) known = known || p == name;
    if (!known) return {};

    const usize n = skeleton.joints.size();
    std::vector<Vec4> out(n, Vec4{0, 0, 0, 0});
    std::vector<Vec4> delta(n, Vec4{0, 0, 0, 1});
    std::vector<bool> touched(n, false);
    const double sign = Handedness(skeleton);
    constexpr double kTwoPi = 2.0 * 3.14159265358979323846;

    for (const Channel& ch : kChannels) {
        if (!ch.pose.empty() && ch.pose != name) continue;
        const auto it = skeleton.humanoid.find(std::string(ch.bone));
        if (it == skeleton.humanoid.end()) continue;               // 이름이 없는 뼈는 건너뛴다
        if (it->second < 0 || static_cast<usize>(it->second) >= n) continue;
        const usize j = static_cast<usize>(it->second);
        const double deg = ch.baseDeg + ch.ampDeg * std::sin(kTwoPi * (ch.hz * t + ch.phase));
        delta[j] = QuatMul(AxisAngle(ch.axis, sign * deg), delta[j]);   // 나중 항목이 바깥(뒤에 돈다)
        touched[j] = true;
    }

    for (usize j = 0; j < n; ++j) {
        if (!touched[j]) continue;
        out[j] = QuatNormalize(QuatMul(skeleton.joints[j].r, delta[j]));   // q = qBind ⊗ qDelta
    }
    return out;
}

} // namespace alice::asset
