#pragma once

// What there is to see: a tree of nodes, each somewhere from its parent, with shapes, a light
// or a camera at it. It knows nothing of how it's drawn (renderer.h). Not for several threads
// at once.

#include "x3d/math.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace fbx::x3d {

// Light, not the numbers of a picture: twice as much is twice as bright. fromSrgb() takes the
// numbers a picture or a designer uses.
struct Color {
    float r = 1, g = 1, b = 1, a = 1;
    constexpr bool operator==(const Color&) const = default;
    static Color fromSrgb(uint8_t r, uint8_t g, uint8_t b, float a = 1);
};

struct Vertex {
    Vec3 at, normal;
    float u = 0, v = 0;          // where in its pictures: from their top left
    Vec4 tangent{1, 0, 0, 1};    // along u; w: which way v goes (1 or -1)
};

// The bones a corner goes with (by their place in a Skin's list), and how much with each.
struct Follows {
    std::array<uint16_t, 4> bone{};
    std::array<float, 4> weight{1, 0, 0, 0};
};

// Another look of a shape (glTF: a morph target): a smile, a closed eye. For each of its
// corners how far it goes from where it is at rest, and how its normal changes (or none).
struct Look {
    std::vector<Vec3> move = {}, normal = {};
};

// A shape, of triangles whose corners go counterclockwise seen from outside. It never changes:
// a new shape is a new Mesh.
class Mesh {
public:
    // Null if an index is past the vertices, or they aren't in threes, or a place isn't a number.
    // `follows`: for a shape that bones bend (Node::skin), one for each vertex, or null. Its
    // weights are made to come to 1; ones that can't be count as 0, and with none at all the
    // corner goes with its first bone.
    // `looks`: what it can change to (Node::looks says how much of each). Null if one hasn't as
    // many as there are vertices, or a number in it is none.
    [[nodiscard]] static std::shared_ptr<const Mesh> make(std::vector<Vertex> vertices, std::vector<uint32_t> indices, std::vector<Follows> follows = {},
                                                          std::vector<Look> looks = {});
    // Round the origin. (Sizes that aren't above 0 are taken as very small.)
    [[nodiscard]] static std::shared_ptr<const Mesh> box(Vec3 size = {1, 1, 1});
    [[nodiscard]] static std::shared_ptr<const Mesh> sphere(float radius = 0.5f, int around = 48);
    [[nodiscard]] static std::shared_ptr<const Mesh> plane(float width = 1, float depth = 1);   // facing up

    std::span<const Vertex> vertices() const { return vertices_; }
    std::span<const uint32_t> indices() const { return indices_; }
    std::span<const Follows> follows() const { return follows_; }   // none: no bones bend it
    std::span<const Look> looks() const { return looks_; }
    const Box& bounds() const { return bounds_; }         // at rest
    uint64_t id() const { return id_; }   // no other's, ever

private:
    Mesh() = default;
    std::vector<Vertex> vertices_;
    std::vector<uint32_t> indices_;
    std::vector<Follows> follows_;
    std::vector<Look> looks_;
    Box bounds_;
    uint64_t id_ = 0;
};

// Tangents for vertices that have none, worked out from where each triangle's corners are
// in the picture (u, v) and in space: along u, square to the normal; w says which way up
// the picture is on the shape. A corner whose triangles are all a line in the picture gets
// any direction square to its normal. Indices past the vertices are left out.
void addTangents(std::span<Vertex> vertices, std::span<const uint32_t> indices);

// A picture that a material is made of. It never changes: another picture is another
// Texture.
class Texture {
public:
    enum class Wrap : uint8_t { Repeat, Clamp, Mirror };
    struct Options {
        // The numbers of a picture as a screen shows it (sRGB): a colour. False: numbers
        // as they are, which a normal map's and a roughness map's are.
        bool color = true;
        Wrap wrap_u = Wrap::Repeat, wrap_v = Wrap::Repeat;   // past its edges
        bool smooth = true;     // between its pixels, when it's seen larger; false: in squares
        bool mipmaps = true;    // smaller copies, for when it's seen small: no shimmer
        constexpr bool operator==(const Options&) const = default;
    };
    // RGBA, 8 bits each, a row after another from the top left; alpha is not multiplied
    // in. Null if there isn't width * height * 4 of it, or a side is 0 or over kMaxSide.
    [[nodiscard]] static std::shared_ptr<const Texture> make(uint32_t width, uint32_t height, std::vector<uint8_t> rgba, Options options);
    [[nodiscard]] static std::shared_ptr<const Texture> make(uint32_t width, uint32_t height, std::vector<uint8_t> rgba) { return make(width, height, std::move(rgba), Options{}); }

    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    std::span<const uint8_t> pixels() const { return pixels_; }
    const Options& options() const { return options_; }
    uint64_t id() const { return id_; }   // no other's, ever

    // Half the size (a side of 1 stays 1), each pixel what the four it was made of come
    // to together: in light if `color`, and a see-through pixel's colour counts as little
    // as it's seen. What the renderer makes the smaller copies with.
    [[nodiscard]] static std::vector<uint8_t> halved(std::span<const uint8_t> rgba, uint32_t width, uint32_t height, bool color);

    static constexpr uint32_t kMaxSide = 8192;

private:
    Texture() = default;
    std::vector<uint8_t> pixels_;
    uint32_t width_ = 0, height_ = 0;
    Options options_;
    uint64_t id_ = 0;
};

enum class AlphaMode : uint8_t {
    Opaque,   // base.a is nothing to it
    Blend,    // seen through, as much as base.a says
    Cut,      // all there or not at all: not where base.a (with its picture's) is under `cut`
};

struct Material {
    Color base = {};          // of its light when it isn't metal; of its reflections when it is
    float metal = 0;       // 0 or 1, mostly
    float rough = 0.6f;    // 0 a mirror, 1 chalk
    Color glow{0, 0, 0};   // what it shines with by itself
    AlphaMode alpha = AlphaMode::Opaque;
    bool two_sided = false;   // seen from behind too
    // Pictures laid over the shape by its vertices' u and v, as glTF 2.0 has them. Each
    // multiplies the number above it stands for, so with none the numbers are all there is.
    std::shared_ptr<const Texture> base_map = {};          // a colour picture: base's colour, and its alpha
    std::shared_ptr<const Texture> metal_rough_map = {};   // numbers: green is rough, blue is metal
    std::shared_ptr<const Texture> normal_map = {};        // numbers: which way the surface faces, by its tangents
    std::shared_ptr<const Texture> glow_map = {};          // a colour picture
    float cut = 0.5f;      // for AlphaMode::Cut: leaves, fences, hair
};

// A part of a node: a shape, and what it's made of (null: Material{}).
struct Part {
    std::shared_ptr<const Mesh> mesh;
    std::shared_ptr<const Material> material = {};
};

// It shines along its node's -Z (a point: everywhere).
struct Light {
    enum class Kind : uint8_t { Sun, Point, Spot };
    Kind kind = Kind::Sun;
    Color color = {};
    // 1: a white wall facing it is just white; from a point or a spot, one a metre away.
    float power = 1;
    float range = 0;                                     // nothing's lit past it (0: no end)
    float inner = 0, outer = degrees(45);                // a spot's: full up to inner, none past outer
    // A sun's: what's in its way leaves the rest in its shade. One sun's at a time: the
    // first in the tree that asks. (Parts that are seen through shade nothing.)
    bool shadows = false;
};

// It looks along its node's -Z, +Y up.
struct Camera {
    float fov_y = degrees(45);   // from bottom to top
    float near = 0.05f, far = 1000;
    bool orthographic = false;   // no perspective: `height` metres are seen from bottom to top
    float height = 2;
    Mat4 projection(float aspect) const;   // to a depth of 1 at near, 0 at far
};

class Node;

// The bones that bend a shape: nodes, moved and turned as any others are. Several nodes
// may have the same one (a body and its clothes).
struct Skin {
    // They must outlive the skin's use, as an animation's do, and be in the same tree as
    // what they bend.
    std::vector<const Node*> bones;
    // For each bone, from the shape's own space to the bone's, as they were when the one was
    // fitted to the other: the way back (invertPlacement) from the bone's place in the
    // shape's space. One that's missing: they're the same.
    std::vector<Mat4> unbend;
};

class Node {
public:
    explicit Node(std::string node_name = {}) : name(std::move(node_name)) {}
    Node(const Node&) = delete;
    Node& operator=(const Node&) = delete;

    std::string name;
    Vec3 move;
    Quat turn;
    Vec3 scale{1, 1, 1};
    std::vector<Part> parts;
    // Set: the parts whose corners follow bones are where the bones are, wherever this node
    // itself is (as in glTF). The other parts are as ever.
    std::shared_ptr<const Skin> skin;
    // How much of each of its shapes' other looks shows: 0 none, 1 all of it; several at once
    // add up. (Past the end: 0.)
    std::vector<float> looks;
    std::optional<Light> light;
    std::optional<Camera> camera;
    bool shown = true;   // and everything under it

    Node& add(std::string child_name = {});
    Node& add(std::unique_ptr<Node> child);         // (null: a new one)
    Node& add(std::shared_ptr<const Mesh> mesh, Material material = {});   // a new one that shows it
    // Out of the tree, for elsewhere. Null if it isn't a child of this one.
    std::unique_ptr<Node> take(Node& child);

    Node* parent() const { return parent_; }
    std::span<const std::unique_ptr<Node>> children() const { return children_; }
    Node* find(std::string_view its_name);          // this one or one under it, the first

    Mat4 placement() const { return Mat4::placed(move, normalize(turn), scale); }
    Mat4 world() const;
    // Turned to look at a place in the world, from where it is.
    void lookAt(Vec3 target, Vec3 up = {0, 1, 0});

private:
    Node* parent_ = nullptr;
    std::vector<std::unique_ptr<Node>> children_;
};

// A shape as a node's bones and looks have it now: its corners in the world, their normals and
// tangents too.
struct Bent {
    std::vector<Vertex> vertices;
    Box bounds;
    bool mirrored = false;   // it's turned inside out, as a scale below 0 does
};
// Whether they have it otherwise than at rest at all; bend() is false, and does nothing, if not.
// (Drawing, picking and bounds() use both by themselves. `out`'s memory is used again.)
bool bends(const Mesh& mesh, const Node& node);
bool bend(const Mesh& mesh, const Node& node, Bent& out);

// How nodes move in time: for each of some nodes, where it is, how it's turned, how large it
// is or which looks it has at certain moments, and how it gets from one to the next.
struct Animation {
    struct Track {
        enum class What : uint8_t { Move, Turn, Scale, Looks };
        enum class How : uint8_t { Step, Linear, Curve };   // (Curve: glTF's cubic spline)
        // The node it moves. It must outlive the animation's use: a track whose node has
        // been taken out of the tree and dropped must be dropped too.
        Node* node = nullptr;
        What what = What::Move;
        How how = How::Linear;
        std::vector<float> times;    // seconds, each later than the one before
        // For each time 3 numbers (Move, Scale), 4 (Turn: x, y, z, w) or one for each look, the
        // same number of them every time; with Curve three times as many: the slope in, the value, the slope out.
        std::vector<float> values;
    };
    std::string name;
    std::vector<Track> tracks;
    float length = 0;   // seconds: the last moment any track has

    // Puts every node where it is at `seconds`; before the first moment a track has as at
    // it, after its last as at that. `loop`: past `length` it starts again. Tracks whose
    // numbers don't fit are left alone.
    void apply(float seconds, bool loop = true) const;
};

struct Ray {
    Vec3 from, direction;
};
struct Hit {
    const Node* node = nullptr;
    Vec3 at, normal;       // in the world; the normal is the triangle's, towards the ray
    float distance = 0;
};

class Scene {
public:
    Node& root() { return root_; }
    const Node& root() const { return root_; }

    Color sky{0.02f, 0.02f, 0.025f};       // behind everything (a < 1: what's behind the view shows)
    Color ambient{0.15f, 0.15f, 0.17f};    // light from everywhere
    // Where it's seen from. One that isn't in the tree, or has no camera, isn't used: the
    // first camera in the tree is.
    const Node* camera = nullptr;

    const Node* activeCamera() const;
    Box bounds() const;                    // of everything shown
    // What a ray meets first. rayAt(): the ray through a place in the picture, 0..1 from its top left.
    std::optional<Hit> pick(const Ray& ray) const;
    std::optional<Ray> rayAt(float x, float y, float aspect) const;

private:
    Node root_;
};

// From the world to a camera at `world`, whose scale is nothing to it.
Mat4 viewFrom(const Mat4& world);

}  // namespace fbx::x3d
