#include "x3d/scene.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <utility>

namespace fbx::x3d {

// ── mathematics ──────────────────────────────────────────────────────────────

namespace {
Quat fromAxes(Vec3 x, Vec3 y, Vec3 z) {   // each of length 1, square to the others
    const float trace = x.x + y.y + z.z;
    if (trace > 0) {
        const float s = std::sqrt(trace + 1) * 2;
        return normalize(Quat{(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, s / 4});
    }
    if (x.x > y.y && x.x > z.z) {
        const float s = std::sqrt(1 + x.x - y.y - z.z) * 2;
        return normalize(Quat{s / 4, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s});
    }
    if (y.y > z.z) {
        const float s = std::sqrt(1 + y.y - x.x - z.z) * 2;
        return normalize(Quat{(y.x + x.y) / s, s / 4, (z.y + y.z) / s, (z.x - x.z) / s});
    }
    const float s = std::sqrt(1 + z.z - x.x - y.y) * 2;
    return normalize(Quat{(z.x + x.z) / s, (z.y + y.z) / s, s / 4, (x.y - y.x) / s});
}

Vec3 anySquareTo(Vec3 a) { return normalize(cross(a, std::abs(a.x) < 0.9f ? Vec3{1, 0, 0} : Vec3{0, 0, 1}), {1, 0, 0}); }
}  // namespace

Quat Quat::looking(Vec3 direction, Vec3 up) {
    const Vec3 z = -normalize(direction, {0, 0, -1});
    const Vec3 side = cross(normalize(up, {0, 1, 0}), z);
    const Vec3 x = length(side) > 1e-4f ? normalize(side) : anySquareTo(z);   // (straight up or down)
    return fromAxes(x, cross(z, x), z);
}

bool invertPlacement(const Mat4& a, Mat4& out) {
    const Vec3 x = a.column(0), y = a.column(1), z = a.column(2), t = a.column(3);
    const float d = determinant3(a);
    if (!std::isfinite(d) || std::abs(d) < 1e-30f) return false;
    const Vec3 r0 = cross(y, z) * (1 / d), r1 = cross(z, x) * (1 / d), r2 = cross(x, y) * (1 / d);
    out = {{r0.x, r1.x, r2.x, 0, r0.y, r1.y, r2.y, 0, r0.z, r1.z, r2.z, 0, -dot(r0, t), -dot(r1, t), -dot(r2, t), 1}};
    return true;
}

Box transformed(const Mat4& a, const Box& b) {
    Box r;
    if (b.empty()) return r;
    for (int i = 0; i < 8; ++i) r.add(transformPoint(a, b.corner(i)));
    return r;
}

Mat4 viewFrom(const Mat4& world) {
    const Vec3 z = normalize(world.column(2));
    const Vec3 side = cross(world.column(1), z);
    const Vec3 x = length(side) > 1e-20f ? normalize(side) : anySquareTo(z);
    const Vec3 y = cross(z, x), t = world.column(3);
    return {{x.x, y.x, z.x, 0, x.y, y.y, z.y, 0, x.z, y.z, z.z, 0, -dot(x, t), -dot(y, t), -dot(z, t), 1}};
}

Color Color::fromSrgb(uint8_t r, uint8_t g, uint8_t b, float a) {
    const auto light = [](uint8_t c) {
        const float v = static_cast<float>(c) / 255.0f;
        return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    };
    return {light(r), light(g), light(b), a};
}

// ── shapes ───────────────────────────────────────────────────────────────────

std::shared_ptr<const Mesh> Mesh::make(std::vector<Vertex> vertices, std::vector<uint32_t> indices, std::vector<Follows> follows, std::vector<Look> looks) {
    static std::atomic<uint64_t> next{1};
    if (vertices.empty() || indices.empty() || indices.size() % 3 != 0) return nullptr;
    if (vertices.size() > std::numeric_limits<uint32_t>::max() || indices.size() > std::numeric_limits<uint32_t>::max()) return nullptr;
    for (const uint32_t i : indices)
        if (i >= vertices.size()) return nullptr;
    if (!follows.empty() && follows.size() != vertices.size()) return nullptr;
    for (const Look& l : looks) {
        if (l.move.size() != vertices.size() || (!l.normal.empty() && l.normal.size() != vertices.size())) return nullptr;
        if (!std::all_of(l.move.begin(), l.move.end(), finite) || !std::all_of(l.normal.begin(), l.normal.end(), finite)) return nullptr;
    }
    for (Follows& f : follows) {
        float all = 0;
        for (float& w : f.weight) all += w = w > 0 && w <= 1e6f ? w : 0;
        if (all > 1e-6f) for (float& w : f.weight) w /= all;
        else f.weight = {1, 0, 0, 0};
    }
    auto mesh = std::shared_ptr<Mesh>(new Mesh);
    for (const Vertex& v : vertices) {
        if (!finite(v.at)) return nullptr;
        mesh->bounds_.add(v.at);
    }
    mesh->vertices_ = std::move(vertices);
    mesh->indices_ = std::move(indices);
    mesh->follows_ = std::move(follows);
    mesh->looks_ = std::move(looks);
    mesh->id_ = next.fetch_add(1);
    return mesh;
}

namespace {
float atLeastTiny(float s) { return s > 1e-6f && std::isfinite(s) ? s : 1e-6f; }
}  // namespace

std::shared_ptr<const Mesh> Mesh::box(Vec3 size) {
    const Vec3 h = Vec3{atLeastTiny(size.x), atLeastTiny(size.y), atLeastTiny(size.z)} * 0.5f;
    std::vector<Vertex> v;
    std::vector<uint32_t> i;
    for (int side = 0; side < 6; ++side) {
        const float s = side % 2 ? -1.0f : 1.0f;
        // Outwards, and along the face's u; v goes down it.
        const Vec3 n = side < 2 ? Vec3{s, 0, 0} : side < 4 ? Vec3{0, s, 0} : Vec3{0, 0, s};
        const Vec3 along = side < 2 ? Vec3{0, 0, -s} : side < 4 ? Vec3{1, 0, 0} : Vec3{s, 0, 0};
        const Vec3 up = cross(n, along);
        const auto first = static_cast<uint32_t>(v.size());
        for (int c = 0; c < 4; ++c) {
            const float a = c == 1 || c == 2 ? 1.0f : -1.0f, b = c >= 2 ? 1.0f : -1.0f;
            v.push_back({(n + along * a + up * b) * h, n, (a + 1) / 2, (1 - b) / 2, {along.x, along.y, along.z, 1}});
        }
        for (const uint32_t c : {0u, 1u, 2u, 0u, 2u, 3u}) i.push_back(first + c);
    }
    return make(std::move(v), std::move(i));
}

std::shared_ptr<const Mesh> Mesh::sphere(float radius, int around) {
    radius = atLeastTiny(radius);
    around = std::clamp(around, 3, 512);
    const int down = std::max(2, around / 2);
    std::vector<Vertex> v;
    std::vector<uint32_t> i;
    for (int row = 0; row <= down; ++row)
        for (int c = 0; c <= around; ++c) {
            const float t = kPi * static_cast<float>(row) / static_cast<float>(down);
            const float p = 2 * kPi * static_cast<float>(c) / static_cast<float>(around);
            const Vec3 n{std::sin(t) * std::sin(p), std::cos(t), std::sin(t) * std::cos(p)};
            v.push_back({n * radius, n, static_cast<float>(c) / static_cast<float>(around), static_cast<float>(row) / static_cast<float>(down),
                         {std::cos(p), 0, -std::sin(p), 1}});
        }
    for (int row = 0; row < down; ++row)
        for (int c = 0; c < around; ++c) {
            const auto a = static_cast<uint32_t>(row * (around + 1) + c), b = a + static_cast<uint32_t>(around) + 1;
            if (row > 0) i.insert(i.end(), {a, b, a + 1});               // (at a pole one of the two
            if (row < down - 1) i.insert(i.end(), {a + 1, b, b + 1});    // is no triangle)
        }
    return make(std::move(v), std::move(i));
}

std::shared_ptr<const Mesh> Mesh::plane(float width, float depth) {
    const float w = atLeastTiny(width) / 2, d = atLeastTiny(depth) / 2;
    const Vec3 up{0, 1, 0};
    const Vec4 along{1, 0, 0, 1};
    return make({{{-w, 0, d}, up, 0, 1, along}, {{w, 0, d}, up, 1, 1, along}, {{w, 0, -d}, up, 1, 0, along}, {{-w, 0, -d}, up, 0, 0, along}},
                {0, 1, 2, 0, 2, 3});
}

void addTangents(std::span<Vertex> vertices, std::span<const uint32_t> indices) {
    std::vector<Vec3> along(vertices.size()), up(vertices.size());
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        const uint32_t ia = indices[i], ib = indices[i + 1], ic = indices[i + 2];
        if (ia >= vertices.size() || ib >= vertices.size() || ic >= vertices.size()) continue;
        const Vertex &a = vertices[ia], &b = vertices[ib], &c = vertices[ic];
        const Vec3 e1 = b.at - a.at, e2 = c.at - a.at;
        const float u1 = b.u - a.u, v1 = b.v - a.v, u2 = c.u - a.u, v2 = c.v - a.v;
        const float d = u1 * v2 - u2 * v1;
        if (!std::isfinite(d) || std::abs(d) < 1e-20f) continue;
        // Where a step along u goes in space, and a step up the picture (against v).
        const Vec3 t = (e1 * v2 - e2 * v1) * (1 / d), s = (e1 * u2 - e2 * u1) * (1 / d);
        for (const uint32_t k : {ia, ib, ic}) {
            along[k] = along[k] + t;
            up[k] = up[k] + s;
        }
    }
    for (size_t i = 0; i < vertices.size(); ++i) {
        const Vec3 n = normalize(vertices[i].normal, {0, 1, 0});
        const Vec3 flat = along[i] - n * dot(n, along[i]);
        const Vec3 t = finite(flat) && length(flat) > 1e-12f ? normalize(flat) : anySquareTo(n);
        vertices[i].tangent = {t.x, t.y, t.z, dot(cross(n, t), up[i]) < 0 ? -1.0f : 1.0f};
    }
}

// ── pictures ─────────────────────────────────────────────────────────────────

std::shared_ptr<const Texture> Texture::make(uint32_t width, uint32_t height, std::vector<uint8_t> rgba, Options options) {
    static std::atomic<uint64_t> next{1};
    if (!width || !height || width > kMaxSide || height > kMaxSide) return nullptr;
    if (rgba.size() != size_t{width} * height * 4) return nullptr;
    auto t = std::shared_ptr<Texture>(new Texture);
    t->pixels_ = std::move(rgba);
    t->width_ = width;
    t->height_ = height;
    t->options_ = options;
    t->id_ = next.fetch_add(1);
    return t;
}

std::vector<uint8_t> Texture::halved(std::span<const uint8_t> rgba, uint32_t width, uint32_t height, bool color) {
    const uint32_t w = std::max(1u, width / 2), h = std::max(1u, height / 2);
    std::vector<uint8_t> out(size_t{w} * h * 4);
    if (rgba.size() < size_t{width} * height * 4) return out;
    // A screen's numbers to light and back, as fromSrgb() has it.
    static const auto light = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i) {
            const float v = static_cast<float>(i) / 255.0f;
            t[static_cast<size_t>(i)] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    const auto shown = [](float v) {
        v = std::clamp(v, 0.0f, 1.0f);
        return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f;
    };
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            float sum[3] = {0, 0, 0}, plain[3] = {0, 0, 0}, seen = 0;
            int n = 0;
            for (uint32_t dy = 0; dy < 2; ++dy)
                for (uint32_t dx = 0; dx < 2; ++dx) {
                    const uint32_t sx = std::min(x * 2 + dx, width - 1), sy = std::min(y * 2 + dy, height - 1);
                    const uint8_t* p = &rgba[(size_t{sy} * width + sx) * 4];
                    const float a = static_cast<float>(p[3]) / 255.0f;
                    for (int c = 0; c < 3; ++c) {
                        const float v = color ? light[p[c]] : static_cast<float>(p[c]) / 255.0f;
                        sum[c] += v * a;
                        plain[c] += v;
                    }
                    seen += a;
                    ++n;
                }
            uint8_t* o = &out[(size_t{y} * w + x) * 4];
            for (int c = 0; c < 3; ++c) {
                // (Nothing of it seen: the plain mean, so that no edge goes dark.)
                const float v = seen > 0 ? sum[c] / seen : plain[c] / static_cast<float>(n);
                o[c] = static_cast<uint8_t>(std::lround((color ? shown(v) : v) * 255.0f));
            }
            o[3] = static_cast<uint8_t>(std::lround(seen / static_cast<float>(n) * 255.0f));
        }
    return out;
}

// ── movement ─────────────────────────────────────────────────────────────────

namespace {
Quat between(Quat a, Quat b, float t) {   // the short way round, evenly
    float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (d < 0) b = {-b.x, -b.y, -b.z, -b.w}, d = -d;
    if (d > 0.9995f) return normalize(Quat{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t});
    const float angle = std::acos(std::clamp(d, -1.0f, 1.0f)), s = std::sin(angle);
    const float wa = std::sin((1 - t) * angle) / s, wb = std::sin(t * angle) / s;
    return normalize(Quat{a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb});
}
}  // namespace

void Animation::apply(float seconds, bool loop) const {
    if (!std::isfinite(seconds)) return;
    if (loop && length > 0) seconds = seconds - std::floor(seconds / length) * length;
    std::vector<float> value_now;
    for (const Track& t : tracks) {
        const size_t n = t.times.size(), kinds = t.how == Track::How::Curve ? 3 : 1;
        const size_t parts = t.what == Track::What::Turn ? 4 : t.what != Track::What::Looks ? 3 : n ? t.values.size() / n / kinds : 0;
        const size_t each = parts * kinds;
        if (!t.node || !n || !parts || t.values.size() < n * each) continue;
        // The moment at or before now, and how far on to the next.
        const size_t after = static_cast<size_t>(std::upper_bound(t.times.begin(), t.times.end(), seconds) - t.times.begin());
        const size_t i = after ? after - 1 : 0, j = std::min(after, n - 1);
        const float span = t.times[j] - t.times[i];
        const float f = after && j != i && span > 0 ? std::clamp((seconds - t.times[i]) / span, 0.0f, 1.0f) : 0.0f;
        const auto value = [&](size_t key, size_t which) { return &t.values[key * each + (t.how == Track::How::Curve ? parts * which : 0)]; };
        value_now.assign(std::max<size_t>(parts, 4), 0);
        std::vector<float>& v = value_now;
        if (t.how == Track::How::Step || i == j) {
            std::copy_n(value(i, 1), parts, v.begin());
        } else if (t.how == Track::How::Curve) {
            const float f2 = f * f, f3 = f2 * f;
            const float *p0 = value(i, 1), *m0 = value(i, 2), *p1 = value(j, 1), *m1 = value(j, 0);
            for (size_t c = 0; c < parts; ++c)
                v[c] = (2 * f3 - 3 * f2 + 1) * p0[c] + (f3 - 2 * f2 + f) * span * m0[c] + (-2 * f3 + 3 * f2) * p1[c] + (f3 - f2) * span * m1[c];
        } else if (t.what == Track::What::Turn) {
            const float *a = value(i, 1), *b = value(j, 1);
            const Quat q = between(normalize(Quat{a[0], a[1], a[2], a[3]}), normalize(Quat{b[0], b[1], b[2], b[3]}), f);
            v[0] = q.x, v[1] = q.y, v[2] = q.z, v[3] = q.w;
        } else {
            const float *a = value(i, 1), *b = value(j, 1);
            for (size_t c = 0; c < parts; ++c) v[c] = a[c] + (b[c] - a[c]) * f;
        }
        if (!std::all_of(v.begin(), v.end(), [](float f_) { return std::isfinite(f_); })) continue;
        if (t.what == Track::What::Looks) t.node->looks.assign(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(parts));
        else if (t.what == Track::What::Move) t.node->move = {v[0], v[1], v[2]};
        else if (t.what == Track::What::Scale) t.node->scale = {v[0], v[1], v[2]};
        else t.node->turn = normalize(Quat{v[0], v[1], v[2], v[3]});
    }
}

// ── the tree ─────────────────────────────────────────────────────────────────

Mat4 Camera::projection(float aspect) const {
    aspect = aspect > 1e-6f && std::isfinite(aspect) ? aspect : 1;
    Mat4 p;
    p.m.fill(0);
    if (orthographic) {
        const float n = std::isfinite(near) ? near : 0, f = far > n && std::isfinite(far) ? far : n + 1;
        const float h = atLeastTiny(height);
        p.at(0, 0) = 2 / (h * aspect);
        p.at(1, 1) = 2 / h;
        p.at(2, 2) = 1 / (f - n);
        p.at(2, 3) = f / (f - n);
        p.at(3, 3) = 1;
        return p;
    }
    const float n = near > 1e-6f && std::isfinite(near) ? near : 1e-3f, f = far > n && std::isfinite(far) ? far : n * 1e6f;
    const float focal = 1 / std::tan(std::clamp(std::isfinite(fov_y) ? fov_y : degrees(45), degrees(0.1f), degrees(179)) / 2);
    p.at(0, 0) = focal / aspect;
    p.at(1, 1) = focal;
    p.at(2, 2) = n / (f - n);
    p.at(2, 3) = f * n / (f - n);
    p.at(3, 2) = -1;
    return p;
}

Node& Node::add(std::string child_name) { return add(std::make_unique<Node>(std::move(child_name))); }

Node& Node::add(std::unique_ptr<Node> child) {
    if (!child) child = std::make_unique<Node>();
    child->parent_ = this;
    return *children_.emplace_back(std::move(child));
}

Node& Node::add(std::shared_ptr<const Mesh> mesh, Material material) {
    Node& child = add();
    if (mesh) child.parts.push_back({std::move(mesh), std::make_shared<const Material>(std::move(material))});
    return child;
}

std::unique_ptr<Node> Node::take(Node& child) {
    const auto it = std::find_if(children_.begin(), children_.end(), [&](const auto& c) { return c.get() == &child; });
    if (it == children_.end()) return nullptr;
    std::unique_ptr<Node> taken = std::move(*it);
    children_.erase(it);
    taken->parent_ = nullptr;
    return taken;
}

Node* Node::find(std::string_view its_name) {
    if (name == its_name) return this;
    for (const auto& c : children_)
        if (Node* found = c->find(its_name)) return found;
    return nullptr;
}

Mat4 Node::world() const {
    Mat4 m = placement();
    for (const Node* n = parent_; n; n = n->parent_) m = n->placement() * m;
    return m;
}

void Node::lookAt(Vec3 target, Vec3 up) {
    Mat4 back;
    if (parent_ && invertPlacement(parent_->world(), back)) {
        target = transformPoint(back, target);
        up = transformDirection(back, up);
    }
    turn = Quat::looking(target - move, up);
}

namespace {
bool byBones(const Mesh& mesh, const Node& node) { return !mesh.follows().empty() && node.skin && !node.skin->bones.empty(); }
}  // namespace

bool bends(const Mesh& mesh, const Node& node) {
    if (byBones(mesh, node)) return true;
    for (size_t i = 0; i < std::min(mesh.looks().size(), node.looks.size()); ++i)
        if (node.looks[i] != 0 && std::isfinite(node.looks[i])) return true;
    return false;
}

bool bend(const Mesh& mesh, const Node& node, Bent& out) {
    if (!bends(mesh, node)) return false;
    const auto rest = mesh.vertices();
    out.vertices.assign(rest.begin(), rest.end());
    // Its looks first, in its own space...
    for (size_t i = 0; i < std::min(mesh.looks().size(), node.looks.size()); ++i) {
        const float much = node.looks[i];
        if (much == 0 || !std::isfinite(much)) continue;
        const Look& l = mesh.looks()[i];
        for (size_t k = 0; k < rest.size(); ++k) out.vertices[k].at = out.vertices[k].at + l.move[k] * much;
        for (size_t k = 0; k < l.normal.size(); ++k) out.vertices[k].normal = out.vertices[k].normal + l.normal[k] * much;
    }
    // ...then into the world, by its bones or by its node.
    const auto follows = mesh.follows();
    const bool bones = byBones(mesh, node);
    std::vector<Mat4> now(bones ? node.skin->bones.size() : 1);
    if (!bones) now[0] = node.world();
    for (size_t i = 0; bones && i < now.size(); ++i) {
        if (node.skin->bones[i]) now[i] = node.skin->bones[i]->world();
        if (i < node.skin->unbend.size()) now[i] = now[i] * node.skin->unbend[i];
    }
    out.bounds = {};
    out.mirrored = determinant3(now[0]) < 0;
    for (size_t i = 0; i < rest.size(); ++i) {
        Mat4 m = now[0];
        if (bones) {
            const Follows& f = follows[i];
            m.m.fill(0);
            for (size_t k = 0; k < 4; ++k) {
                if (f.weight[k] == 0) continue;
                const Mat4& b = now[f.bone[k] < now.size() ? f.bone[k] : 0];
                for (size_t e = 0; e < 16; ++e) m.m[e] += b.m[e] * f.weight[k];
            }
        }
        Vertex& v = out.vertices[i];
        v.at = transformPoint(m, v.at);
        if (!finite(v.at)) v.at = {};
        // As scene.vert does it: normals by the cofactors, tangents as places.
        const Vec3 x = m.column(0), y = m.column(1), z = m.column(2);
        const float side = dot(x, cross(y, z)) < 0 ? -1.0f : 1.0f;
        v.normal = normalize((cross(y, z) * v.normal.x + cross(z, x) * v.normal.y + cross(x, y) * v.normal.z) * side, rest[i].normal);
        const Vec3 along = transformDirection(m, {v.tangent.x, v.tangent.y, v.tangent.z});
        v.tangent = {along.x, along.y, along.z, v.tangent.w * side};
        out.bounds.add(v.at);
    }
    return true;
}

// ── the scene ────────────────────────────────────────────────────────────────

namespace {
// `wanted` if it's in the tree (only compared: it may be long gone), else the first with a camera.
void findCamera(const Node& n, const Node* wanted, const Node*& found, const Node*& first) {
    if (&n == wanted && n.camera) found = &n;
    if (!first && n.camera) first = &n;
    for (const auto& c : n.children()) {
        if (found) return;
        findCamera(*c, wanted, found, first);
    }
}

void addBounds(const Node& n, const Mat4& above, Box& all) {
    if (!n.shown) return;
    const Mat4 world = above * n.placement();
    Bent bent;
    for (const Part& p : n.parts)
        if (p.mesh) all.add(bend(*p.mesh, n, bent) ? bent.bounds : transformed(world, p.mesh->bounds()));
    for (const auto& c : n.children()) addBounds(*c, world, all);
}

// Does the ray enter the box before `nearest`? (Zero in a direction divides to an infinity: right.)
bool meets(const Ray& r, const Box& b, float nearest) {
    float in = 0, out = nearest;
    for (const auto& [from, along, low, high] : {std::array{r.from.x, r.direction.x, b.low.x, b.high.x},
                                                 std::array{r.from.y, r.direction.y, b.low.y, b.high.y},
                                                 std::array{r.from.z, r.direction.z, b.low.z, b.high.z}}) {
        if (along == 0) {
            if (from < low || from > high) return false;
            continue;
        }
        const float a = (low - from) / along, c = (high - from) / along;
        in = std::max(in, std::min(a, c));
        out = std::min(out, std::max(a, c));
    }
    return in <= out;
}

void pickIn(const Node& n, const Mat4& above, const Ray& ray, std::optional<Hit>& best) {
    if (!n.shown) return;
    const Mat4 placed = above * n.placement();
    Mat4 back;
    const bool there = !n.parts.empty() && invertPlacement(placed, back);
    if (!n.parts.empty()) {
        Bent bent;
        for (const Part& p : n.parts) {
            if (!p.mesh) continue;
            const bool changed = bend(*p.mesh, n, bent);   // (in the world already)
            if (!changed && !there) continue;
            // In the shape's own space, the direction as long as it comes: distances stay the ray's.
            const Ray own = changed ? ray : Ray{transformPoint(back, ray.from), transformDirection(back, ray.direction)};
            const Mat4 world = changed ? Mat4{} : placed;
            if (!meets(own, changed ? bent.bounds : p.mesh->bounds(), best ? best->distance : std::numeric_limits<float>::max())) continue;
            const auto v = changed ? std::span<const Vertex>{bent.vertices} : p.mesh->vertices();
            const auto idx = p.mesh->indices();
            for (size_t i = 0; i < idx.size(); i += 3) {
                const Vec3 a = v[idx[i]].at, ab = v[idx[i + 1]].at - a, ac = v[idx[i + 2]].at - a;
                const Vec3 q = cross(own.direction, ac);
                const float d = dot(ab, q);
                if (std::abs(d) < 1e-20f) continue;
                const Vec3 from = own.from - a;
                const float s = dot(from, q) / d;
                if (s < 0 || s > 1) continue;
                const Vec3 w = cross(from, ab);
                const float t = dot(own.direction, w) / d;
                if (t < 0 || s + t > 1) continue;
                const float distance = dot(ac, w) / d;
                if (distance < 0 || (best && distance >= best->distance)) continue;
                Vec3 normal = normalize(cross(transformDirection(world, ab), transformDirection(world, ac)));
                if (dot(normal, ray.direction) > 0) normal = -normal;
                best = Hit{&n, ray.from + ray.direction * distance, normal, distance};
            }
        }
    }
    for (const auto& c : n.children()) pickIn(*c, placed, ray, best);
}
}  // namespace

const Node* Scene::activeCamera() const {
    const Node *found = nullptr, *first = nullptr;
    findCamera(root_, camera, found, first);
    return found ? found : first;
}

Box Scene::bounds() const {
    Box all;
    addBounds(root_, {}, all);
    return all;
}

std::optional<Hit> Scene::pick(const Ray& ray) const {
    if (!finite(ray.from) || !finite(ray.direction) || length(ray.direction) < 1e-20f) return std::nullopt;
    std::optional<Hit> best;
    pickIn(root_, {}, {ray.from, normalize(ray.direction)}, best);
    return best;
}

std::optional<Ray> Scene::rayAt(float x, float y, float aspect) const {
    const Node* from = activeCamera();
    if (!from) return std::nullopt;
    const Mat4 p = from->camera->projection(aspect), world = from->world();
    const float cx = (x * 2 - 1) / p.at(0, 0), cy = (1 - y * 2) / p.at(1, 1);
    // The camera's own axes, whatever its nodes are scaled by.
    const Mat4 view = viewFrom(world);
    const Vec3 right{view.at(0, 0), view.at(0, 1), view.at(0, 2)}, up{view.at(1, 0), view.at(1, 1), view.at(1, 2)},
        back{view.at(2, 0), view.at(2, 1), view.at(2, 2)}, at = world.column(3);
    if (from->camera->orthographic) return Ray{at + right * cx + up * cy, -back};
    return Ray{at, normalize(right * cx + up * cy - back)};
}

}  // namespace fbx::x3d
