#pragma once

// The little mathematics a scene needs. As in glTF: right-handed, +Y up, lengths in metres,
// angles in radians. A matrix is kept a column after another and multiplies what's right of it.

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace fbx::x3d {

inline constexpr float kPi = 3.14159265358979f;
constexpr float degrees(float d) { return d * (kPi / 180.0f); }

struct Vec3 {
    float x = 0, y = 0, z = 0;
    constexpr bool operator==(const Vec3&) const = default;
};
struct Vec4 {
    float x = 0, y = 0, z = 0, w = 0;
    constexpr bool operator==(const Vec4&) const = default;
};

constexpr Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
constexpr Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
constexpr Vec3 operator-(Vec3 a) { return {-a.x, -a.y, -a.z}; }
constexpr Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
constexpr Vec3 operator*(float s, Vec3 a) { return a * s; }
constexpr Vec3 operator*(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
constexpr float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
constexpr Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(Vec3 a) { return std::sqrt(dot(a, a)); }
// One of no length (or of none that can be told) becomes `otherwise`.
inline Vec3 normalize(Vec3 a, Vec3 otherwise = {0, 0, 1}) {
    const float l = length(a);
    return l > 1e-20f && std::isfinite(l) ? a * (1.0f / l) : otherwise;
}
inline bool finite(Vec3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

// A turn.
struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
    constexpr bool operator==(const Quat&) const = default;

    // By `angle` round `axis`, counterclockwise as seen with the axis pointing at you.
    static Quat around(Vec3 axis, float angle) {
        const Vec3 a = normalize(axis, {0, 1, 0}) * std::sin(angle / 2);
        return {a.x, a.y, a.z, std::cos(angle / 2)};
    }
    // The turn that makes something looking along -Z (as cameras and lights do) look along
    // `direction`, with `up` as nearly up as it can be.
    static Quat looking(Vec3 direction, Vec3 up = {0, 1, 0});
};

constexpr Quat operator*(Quat a, Quat b) {   // b first, then a
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Quat normalize(Quat q) {
    const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!(l > 1e-20f) || !std::isfinite(l)) return {};
    return {q.x / l, q.y / l, q.z / l, q.w / l};
}
constexpr Vec3 rotate(Quat q, Vec3 v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = 2.0f * cross(u, v);
    return v + q.w * t + cross(u, t);
}

struct Mat4 {
    std::array<float, 16> m{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

    constexpr float at(int row, int column) const { return m[static_cast<size_t>(column * 4 + row)]; }
    constexpr float& at(int row, int column) { return m[static_cast<size_t>(column * 4 + row)]; }
    constexpr Vec3 column(int c) const { return {at(0, c), at(1, c), at(2, c)}; }

    static Mat4 placed(Vec3 move, Quat turn, Vec3 scale) {
        const Vec3 x = rotate(turn, {scale.x, 0, 0}), y = rotate(turn, {0, scale.y, 0}), z = rotate(turn, {0, 0, scale.z});
        return {{x.x, x.y, x.z, 0, y.x, y.y, y.z, 0, z.x, z.y, z.z, 0, move.x, move.y, move.z, 1}};
    }
};

constexpr Mat4 operator*(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int c = 0; c < 4; ++c)
        for (int w = 0; w < 4; ++w)
            r.at(w, c) = a.at(w, 0) * b.at(0, c) + a.at(w, 1) * b.at(1, c) + a.at(w, 2) * b.at(2, c) + a.at(w, 3) * b.at(3, c);
    return r;
}
constexpr Vec4 operator*(const Mat4& a, Vec4 v) {
    return {a.at(0, 0) * v.x + a.at(0, 1) * v.y + a.at(0, 2) * v.z + a.at(0, 3) * v.w,
            a.at(1, 0) * v.x + a.at(1, 1) * v.y + a.at(1, 2) * v.z + a.at(1, 3) * v.w,
            a.at(2, 0) * v.x + a.at(2, 1) * v.y + a.at(2, 2) * v.z + a.at(2, 3) * v.w,
            a.at(3, 0) * v.x + a.at(3, 1) * v.y + a.at(3, 2) * v.z + a.at(3, 3) * v.w};
}
constexpr Vec3 transformPoint(const Mat4& a, Vec3 p) {
    const Vec4 r = a * Vec4{p.x, p.y, p.z, 1};
    return {r.x, r.y, r.z};
}
constexpr Vec3 transformDirection(const Mat4& a, Vec3 d) {
    const Vec4 r = a * Vec4{d.x, d.y, d.z, 0};
    return {r.x, r.y, r.z};
}
// How much of a volume it makes; below 0, it mirrors.
constexpr float determinant3(const Mat4& a) { return dot(a.column(0), cross(a.column(1), a.column(2))); }

// The way back from a placement. False when there's none: it flattens.
bool invertPlacement(const Mat4& a, Mat4& out);

// Where a box round something is: nothing in it until something's added.
struct Box {
    Vec3 low{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    Vec3 high{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};

    constexpr bool empty() const { return low.x > high.x; }
    constexpr Vec3 centre() const { return (low + high) * 0.5f; }
    constexpr void add(Vec3 p) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    constexpr void add(const Box& b) {
        if (!b.empty()) { add(b.low); add(b.high); }
    }
    constexpr Vec3 corner(int i) const { return {i & 1 ? high.x : low.x, i & 2 ? high.y : low.y, i & 4 ? high.z : low.z}; }
};
Box transformed(const Mat4& a, const Box& b);

}  // namespace fbx::x3d
