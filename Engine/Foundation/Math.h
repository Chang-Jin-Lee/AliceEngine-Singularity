// SPDX-License-Identifier: MIT
// AliceEngine-Singularity — Foundation/Math.h
//
// 게임 실행(Play)과 렌더러가 같은 수학 타입을 쓰게 하려고 Foundation 에 둔다.
// 서드파티 수학 라이브러리를 들이지 않기 위해 필요한 만큼만 쓴다.
//
// 규약: 오른손 좌표계가 아니라 **왼손(+X 오른쪽, +Y 위, +Z 화면 안쪽)**. D3D 와 같다.
// 행렬은 행 우선(row-major) 저장, 벡터는 행벡터로 곱한다(v * M). HLSL 에는 전치 없이
// row_major 로 넘긴다. 오일러 각은 도 단위 [pitch(X), yaw(Y), roll(Z)] — transform 스키마와 같다.
#pragma once

#include <cmath>

namespace alice::math {

constexpr float kPi = 3.14159265358979323846f;

inline float Radians(float deg) { return deg * (kPi / 180.0f); }

struct Vec3 {
    float x = 0, y = 0, z = 0;
    Vec3() = default;
    constexpr Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
};

inline float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float Length(const Vec3& v) { return std::sqrt(Dot(v, v)); }
inline Vec3 Normalize(const Vec3& v) {
    const float len = Length(v);
    return len > 1e-8f ? v * (1.0f / len) : Vec3{0, 0, 0};
}

struct Vec2i {
    int x = 0, y = 0;
};

struct Vec4 {
    float x = 0, y = 0, z = 0, w = 0;
};

struct Mat4 {
    float m[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};

    static Mat4 Identity() { return {}; }

    Mat4 operator*(const Mat4& o) const {
        Mat4 r;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                r.m[i][j] = m[i][0] * o.m[0][j] + m[i][1] * o.m[1][j] + m[i][2] * o.m[2][j] +
                            m[i][3] * o.m[3][j];
        return r;
    }

    Vec3 TransformPoint(const Vec3& v) const {
        return {v.x * m[0][0] + v.y * m[1][0] + v.z * m[2][0] + m[3][0],
                v.x * m[0][1] + v.y * m[1][1] + v.z * m[2][1] + m[3][1],
                v.x * m[0][2] + v.y * m[1][2] + v.z * m[2][2] + m[3][2]};
    }

    static Mat4 Translation(const Vec3& t) {
        Mat4 r;
        r.m[3][0] = t.x; r.m[3][1] = t.y; r.m[3][2] = t.z;
        return r;
    }

    static Mat4 Scale(const Vec3& s) {
        Mat4 r;
        r.m[0][0] = s.x; r.m[1][1] = s.y; r.m[2][2] = s.z;
        return r;
    }

    /// 도 단위 오일러. 적용 순서: roll(Z) → pitch(X) → yaw(Y). 유니티와 같은 순서라
    /// 기존 게임 수치를 옮길 때 같은 각도가 같은 모양이 된다.
    static Mat4 RotationEuler(const Vec3& deg) {
        const float px = Radians(deg.x), py = Radians(deg.y), pz = Radians(deg.z);
        const float cx = std::cos(px), sx = std::sin(px);
        const float cy = std::cos(py), sy = std::sin(py);
        const float cz = std::cos(pz), sz = std::sin(pz);
        Mat4 rx, ry, rz;
        rx.m[1][1] = cx;  rx.m[1][2] = sx;  rx.m[2][1] = -sx; rx.m[2][2] = cx;
        ry.m[0][0] = cy;  ry.m[0][2] = -sy; ry.m[2][0] = sy;  ry.m[2][2] = cy;
        rz.m[0][0] = cz;  rz.m[0][1] = sz;  rz.m[1][0] = -sz; rz.m[1][1] = cz;
        return rz * rx * ry;
    }

    /// 단위 쿼터니언 (x, y, z, w) 회전. 이 엔진의 행벡터 규약(v' = v * M)에 맞춘 형태 —
    /// 열벡터 회전 행렬의 전치다. 축-각과 glTF 노드 회전에 쓴다. 좌표계 손잡이와 무관하다(같은 성분이면 같은 회전).
    static Mat4 RotationQuat(float x, float y, float z, float w) {
        Mat4 r;
        r.m[0][0] = 1 - 2 * (y * y + z * z); r.m[0][1] = 2 * (x * y + z * w);     r.m[0][2] = 2 * (x * z - y * w);
        r.m[1][0] = 2 * (x * y - z * w);     r.m[1][1] = 1 - 2 * (x * x + z * z); r.m[1][2] = 2 * (y * z + x * w);
        r.m[2][0] = 2 * (x * z + y * w);     r.m[2][1] = 2 * (y * z - x * w);     r.m[2][2] = 1 - 2 * (x * x + y * y);
        return r;
    }

    /// 축(정규화 필요)과 라디안 각. 오른손 규칙으로 축 둘레를 돈다(열벡터 기준과 같은 회전).
    static Mat4 RotationAxis(const Vec3& axis, float radians) {
        const float s = std::sin(radians * 0.5f);
        return RotationQuat(axis.x * s, axis.y * s, axis.z * s, std::cos(radians * 0.5f));
    }

    Vec3 TransformDirection(const Vec3& v) const {
        return {v.x * m[0][0] + v.y * m[1][0] + v.z * m[2][0],
                v.x * m[0][1] + v.y * m[1][1] + v.z * m[2][1],
                v.x * m[0][2] + v.y * m[1][2] + v.z * m[2][2]};
    }

    /// 일반 4×4 역행렬(여인수 전개). 특이 행렬이면 단위 행렬을 돌려준다.
    Mat4 Inverse() const {
        const float* a = &m[0][0];
        float inv[16];
        inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
        inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
        inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
        inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
        inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
        inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
        inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
        inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
        inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
        inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
        inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
        inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
        inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
        inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
        inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
        inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
        const float det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
        if (std::fabs(det) < 1e-12f) return {};
        Mat4 r;
        for (int i = 0; i < 16; ++i) (&r.m[0][0])[i] = inv[i] / det;
        return r;
    }

    static Mat4 TRS(const Vec3& t, const Vec3& eulerDeg, const Vec3& s) {
        return Scale(s) * RotationEuler(eulerDeg) * Translation(t);
    }

    static Mat4 LookAtLH(const Vec3& eye, const Vec3& target, const Vec3& up) {
        const Vec3 z = Normalize(target - eye);
        const Vec3 x = Normalize(Cross(up, z));
        const Vec3 y = Cross(z, x);
        Mat4 r;
        r.m[0][0] = x.x; r.m[0][1] = y.x; r.m[0][2] = z.x; r.m[0][3] = 0;
        r.m[1][0] = x.y; r.m[1][1] = y.y; r.m[1][2] = z.y; r.m[1][3] = 0;
        r.m[2][0] = x.z; r.m[2][1] = y.z; r.m[2][2] = z.z; r.m[2][3] = 0;
        r.m[3][0] = -Dot(x, eye); r.m[3][1] = -Dot(y, eye); r.m[3][2] = -Dot(z, eye); r.m[3][3] = 1;
        return r;
    }

    static Mat4 PerspectiveLH(float fovYDeg, float aspect, float nearZ, float farZ) {
        const float h = 1.0f / std::tan(Radians(fovYDeg) * 0.5f);
        const float w = h / aspect;
        const float range = farZ / (farZ - nearZ);
        Mat4 r;
        r.m[0][0] = w;
        r.m[1][1] = h;
        r.m[2][2] = range;
        r.m[2][3] = 1;
        r.m[3][2] = -range * nearZ;
        r.m[3][3] = 0;
        return r;
    }

    Mat4 Transposed() const {
        Mat4 r;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) r.m[i][j] = m[j][i];
        return r;
    }
};

/// "#rrggbb" / "#rrggbbaa" → 0..1 RGBA. 실패하면 fallback.
inline Vec4 ParseColor(const char* text, Vec4 fallback = {1, 1, 1, 1}) {
    if (!text || text[0] != '#') return fallback;
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    int n = 0;
    while (text[1 + n]) ++n;
    if (n != 6 && n != 8) return fallback;
    float ch[4] = {1, 1, 1, 1};
    for (int i = 0; i < n / 2; ++i) {
        const int hi = hex(text[1 + i * 2]), lo = hex(text[2 + i * 2]);
        if (hi < 0 || lo < 0) return fallback;
        ch[i] = static_cast<float>(hi * 16 + lo) / 255.0f;
    }
    return {ch[0], ch[1], ch[2], ch[3]};
}

} // namespace alice::math
