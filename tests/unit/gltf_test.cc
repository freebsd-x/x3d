// Models from glTF files (x3d/gltf.h): what's read of a good one, and that a bad one is
// refused and does no harm.
#include "x3d/gltf.h"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstring>

using namespace fbx::x3d;

namespace {

std::string base64(std::string_view bytes) {
    static const char* const kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < bytes.size(); i += 3) {
        unsigned v = 0;
        const size_t n = std::min<size_t>(3, bytes.size() - i);
        for (size_t k = 0; k < 3; ++k) v = v << 8 | (k < n ? static_cast<unsigned char>(bytes[i + k]) : 0u);
        out += kAlphabet[v >> 18 & 63];
        out += kAlphabet[v >> 12 & 63];
        out += n > 1 ? kAlphabet[v >> 6 & 63] : '=';
        out += n > 2 ? kAlphabet[v & 63] : '=';
    }
    return out;
}
template <typename T>
void put(std::string& to, std::initializer_list<T> values) {
    for (const T v : values) to.append(reinterpret_cast<const char*>(&v), sizeof v);
}

// A square of 2 facing +Z: places (48 bytes), normals (48), picture places (32), six
// 16-bit indices (12). 140 bytes.
std::string squareBytes() {
    std::string b;
    put<float>(b, {-1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0});
    put<float>(b, {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1});
    put<float>(b, {0, 1, 1, 1, 1, 0, 0, 0});
    put<uint16_t>(b, {0, 1, 2, 0, 2, 3});
    return b;
}
const char* const kViews = R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":48},
  {"buffer":0,"byteOffset":96,"byteLength":32},{"buffer":0,"byteOffset":128,"byteLength":12}],
 "accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3"},{"bufferView":1,"componentType":5126,"count":4,"type":"VEC3"},
  {"bufferView":2,"componentType":5126,"count":4,"type":"VEC2"},{"bufferView":3,"componentType":5123,"count":6,"type":"SCALAR"}])";

// The square as a model, with `rest` (members, each ending in a comma) and its buffer as `buffer` says.
std::string square(const std::string& rest = R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3}]}],"nodes":[{"mesh":0}],)",
                   const std::string& buffer = "") {
    return R"({"asset":{"version":"2.0"},)" + rest + R"("buffers":[{"byteLength":140)" +
           (buffer.empty() ? R"(,"uri":"data:application/octet-stream;base64,)" + base64(squareBytes()) + "\"" : buffer) + "}]," + kViews + "}";
}
std::string glb(const std::string& json, const std::string& bin) {
    std::string j = json, b = bin;
    while (j.size() % 4) j += ' ';
    while (b.size() % 4) b += '\0';
    std::string out = "glTF";
    put<uint32_t>(out, {2, static_cast<uint32_t>(12 + 8 + j.size() + (b.empty() ? 0 : 8 + b.size())), static_cast<uint32_t>(j.size()), 0x4E4F534A});
    out += j;
    if (!b.empty()) {
        put<uint32_t>(out, {static_cast<uint32_t>(b.size()), 0x004E4942});
        out += b;
    }
    return out;
}
const Node& only(const Model& m) { return *m.root->children()[0]; }

}  // namespace

TEST(Gltf, ASquareIsItsFourCorners) {
    const auto m = loadGltf(square());
    ASSERT_TRUE(m) << m.error();
    EXPECT_TRUE(m->left_out.empty());
    ASSERT_EQ(m->root->children().size(), 1u);
    ASSERT_EQ(only(*m).parts.size(), 1u);
    const Mesh& mesh = *only(*m).parts[0].mesh;
    ASSERT_EQ(mesh.vertices().size(), 4u);
    EXPECT_EQ(std::vector<uint32_t>(mesh.indices().begin(), mesh.indices().end()), (std::vector<uint32_t>{0, 1, 2, 0, 2, 3}));
    EXPECT_EQ(mesh.vertices()[2].at, (Vec3{1, 1, 0}));
    EXPECT_EQ(mesh.vertices()[2].normal, (Vec3{0, 0, 1}));
    EXPECT_EQ(mesh.vertices()[0].v, 1);
    EXPECT_EQ(mesh.vertices()[1].u, 1);
    // It had no tangents: along u, the picture upright.
    EXPECT_NEAR(mesh.vertices()[0].tangent.x, 1, 1e-5f);
    EXPECT_EQ(mesh.vertices()[0].tangent.w, 1);
    EXPECT_FALSE(only(*m).parts[0].material) << "none named: the plain one";
}

TEST(Gltf, TheSameFromAGlbAndFromAFileBeside) {
    const std::string own = R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":3}]}],"nodes":[{"mesh":0}],)";
    auto m = loadGltf(glb(square(own, " "), squareBytes()));   // (no uri: the .glb's own)
    ASSERT_TRUE(m) << m.error();
    ASSERT_EQ(only(*m).parts.size(), 1u);
    // No normals in it: each corner faces as its triangles do.
    EXPECT_NEAR(only(*m).parts[0].mesh->vertices()[1].normal.z, 1, 1e-5f);

    std::string asked;
    GltfSource from;
    from.file = [&](std::string_view name) -> std::optional<std::string> {
        asked = name;
        return squareBytes();
    };
    m = loadGltf(square(own, R"(,"uri":"my%20numbers.bin")"), from);
    ASSERT_TRUE(m) << m.error();
    EXPECT_EQ(asked, "my numbers.bin");
    EXPECT_EQ(only(*m).parts.size(), 1u);
    // Without that file: the model without the shape, and it says so.
    m = loadGltf(square(own, R"(,"uri":"gone.bin")"));
    ASSERT_TRUE(m) << m.error();
    EXPECT_TRUE(only(*m).parts.empty());
    ASSERT_EQ(m->left_out.size(), 1u);
    EXPECT_NE(m->left_out[0].find("gone.bin"), std::string::npos);
}

TEST(Gltf, NodesArePlacedAsTheFileSays) {
    const auto m = loadGltf(square(R"("meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],
      "scene":1,"scenes":[{"nodes":[3]},{"name":"yard","nodes":[0,2]}],
      "cameras":[{"type":"perspective","perspective":{"yfov":0.5,"znear":0.2,"zfar":50}},{"type":"orthographic","orthographic":{"xmag":3,"ymag":2,"znear":1,"zfar":9}}],
      "nodes":[{"name":"arm","translation":[1,2,3],"rotation":[0,0.7071068,0,0.7071068],"scale":[2,2,2],"children":[1]},
               {"name":"hand","mesh":0,"camera":0},
               {"name":"by matrix","matrix":[0,0,-3,0, 0,2,0,0, 1,0,0,0, 5,6,7,1],"camera":1},
               {"name":"elsewhere"}],)"));
    ASSERT_TRUE(m) << m.error();
    EXPECT_EQ(m->root->name, "yard");
    ASSERT_EQ(m->root->children().size(), 2u);
    Node* arm = m->root->find("arm");
    ASSERT_TRUE(arm);
    EXPECT_EQ(arm->move, (Vec3{1, 2, 3}));
    EXPECT_EQ(arm->scale, (Vec3{2, 2, 2}));
    // A quarter turn about Y takes +X to -Z.
    const Vec3 x = transformPoint(arm->world(), {1, 0, 0});
    EXPECT_NEAR(x.x, 1, 1e-4f);
    EXPECT_NEAR(x.z, 3 - 2, 1e-4f);
    Node* hand = m->root->find("hand");
    ASSERT_TRUE(hand);
    EXPECT_EQ(hand->parent(), arm);
    ASSERT_EQ(hand->parts.size(), 1u);
    EXPECT_EQ(hand->parts[0].mesh->indices().size(), 3u) << "no indices: its corners in threes, the fourth left over";
    ASSERT_TRUE(hand->camera);
    EXPECT_FLOAT_EQ(hand->camera->fov_y, 0.5f);
    EXPECT_FLOAT_EQ(hand->camera->far, 50);
    // The matrix does what its numbers say.
    Node* by = m->root->find("by matrix");
    ASSERT_TRUE(by);
    const Vec3 p = transformPoint(by->world(), {1, 1, 1});
    EXPECT_NEAR(p.x, 5 + 1, 1e-4f);
    EXPECT_NEAR(p.y, 6 + 2, 1e-4f);
    EXPECT_NEAR(p.z, 7 - 3, 1e-4f);
    ASSERT_TRUE(by->camera);
    EXPECT_TRUE(by->camera->orthographic);
    EXPECT_FLOAT_EQ(by->camera->height, 4);
    EXPECT_FALSE(m->root->find("elsewhere")) << "not in the scene that's shown";
}

TEST(Gltf, LampsComeWithTheirNodes) {
    const auto m = loadGltf(R"({"asset":{"version":"2.0"},
      "extensions":{"KHR_lights_punctual":{"lights":[{"type":"directional","intensity":3.1415927,"color":[1,0.5,0.25]},
                                                     {"type":"spot","intensity":6.2831853,"range":9,"spot":{"innerConeAngle":0.1,"outerConeAngle":0.6}},
                                                     {"type":"point"}]}},
      "nodes":[{"name":"sun","extensions":{"KHR_lights_punctual":{"light":0}}},{"name":"spot","extensions":{"KHR_lights_punctual":{"light":1}}},
               {"name":"bulb","extensions":{"KHR_lights_punctual":{"light":2}}},{"name":"none","extensions":{"SOMEONE_else":{"light":0}}}]})");
    ASSERT_TRUE(m) << m.error();
    const Node* sun = m->root->find("sun");
    ASSERT_TRUE(sun && sun->light);
    EXPECT_EQ(sun->light->kind, Light::Kind::Sun);
    EXPECT_NEAR(sun->light->power, 1, 1e-5f) << "pi lux: a white wall just white";
    EXPECT_EQ(sun->light->color, (Color{1, 0.5f, 0.25f}));
    EXPECT_FALSE(sun->light->shadows);
    const Node* spot = m->root->find("spot");
    ASSERT_TRUE(spot && spot->light);
    EXPECT_EQ(spot->light->kind, Light::Kind::Spot);
    EXPECT_NEAR(spot->light->power, 2, 1e-5f);
    EXPECT_FLOAT_EQ(spot->light->range, 9);
    EXPECT_FLOAT_EQ(spot->light->inner, 0.1f);
    EXPECT_FLOAT_EQ(spot->light->outer, 0.6f);
    EXPECT_EQ(m->root->find("bulb")->light->kind, Light::Kind::Point);
    EXPECT_FALSE(m->root->find("none")->light);
    EXPECT_FALSE(loadGltf(R"({"asset":{"version":"2.0"},"nodes":[{"extensions":{"KHR_lights_punctual":{"light":4}}}]})")) << "a light that isn't";
}

TEST(Gltf, AnimationsMoveItsNodes) {
    // Times 0, 1, 2 (12 bytes); places (36); turns at 0 and 1... only two of them used (32).
    std::string b;
    put<float>(b, {0, 1, 2});
    put<float>(b, {0, 0, 0, 2, 0, 0, 2, 4, 0});
    put<float>(b, {0, 0, 0, 1, 0, 0.7071068f, 0, 0.7071068f});
    const std::string model = R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":80,"uri":"data:;base64,)" + base64(b) + R"("}],
      "bufferViews":[{"buffer":0,"byteLength":12},{"buffer":0,"byteOffset":12,"byteLength":36},{"buffer":0,"byteOffset":48,"byteLength":32},{"buffer":0,"byteLength":8}],
      "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"SCALAR"},{"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},
                   {"bufferView":2,"componentType":5126,"count":2,"type":"VEC4"},{"bufferView":3,"componentType":5126,"count":2,"type":"SCALAR"}],
      "nodes":[{"name":"cart","children":[1]},{"name":"wheel"},{"name":"not in the scene"}],"scenes":[{"nodes":[0]}],
      "animations":[{"name":"drive","samplers":[{"input":0,"output":1},{"input":3,"output":2,"interpolation":"STEP"},{"input":0,"output":2}],
                     "channels":[{"sampler":0,"target":{"node":0,"path":"translation"}},{"sampler":1,"target":{"node":1,"path":"rotation"}},
                                 {"sampler":0,"target":{"node":2,"path":"translation"}},{"sampler":0,"target":{"node":0,"path":"weights"}},
                                 {"sampler":2,"target":{"node":1,"path":"rotation"}}]},
                    {"name":"nothing","channels":[]}]})";
    auto m = loadGltf(model);
    ASSERT_TRUE(m) << m.error();
    ASSERT_EQ(m->animations.size(), 1u) << "one that moves nothing isn't kept";
    const Animation& drive = m->animations[0];
    EXPECT_EQ(drive.name, "drive");
    EXPECT_FLOAT_EQ(drive.length, 2);
    ASSERT_EQ(drive.tracks.size(), 2u) << "not the node out of the scene, the weights, or the turns with too few numbers";
    Node* cart = m->root->find("cart");
    Node* wheel = m->root->find("wheel");
    EXPECT_EQ(drive.tracks[0].node, cart);
    EXPECT_EQ(drive.tracks[1].how, Animation::Track::How::Step);
    drive.apply(1.5f);
    EXPECT_EQ(cart->move, (Vec3{2, 2, 0}));
    EXPECT_NEAR(wheel->turn.y, 0.7071068f, 1e-5f);
    EXPECT_EQ(m->left_out.size(), 2u);
    // Named wrongly: refused.
    std::string wrong = model;
    wrong.replace(wrong.find(R"("node":2)"), 8, R"("node":7)");
    EXPECT_FALSE(loadGltf(wrong));
    wrong = model;
    wrong.replace(wrong.find(R"({"sampler":1,)"), 13, R"({"sampler":9,)");
    EXPECT_FALSE(loadGltf(wrong));
}

TEST(Gltf, MaterialsAndTheirPictures) {
    std::vector<std::pair<std::string, Texture::Options>> asked;
    GltfSource from;
    from.file = [](std::string_view name) -> std::optional<std::string> {
        if (name == "wood.png") return std::string{"the bytes of wood"};
        return std::nullopt;
    };
    from.picture = [&](std::string_view bytes, const Texture::Options& o) -> std::shared_ptr<const Texture> {
        asked.emplace_back(bytes, o);
        if (bytes == "broken") return nullptr;
        return Texture::make(1, 1, {1, 2, 3, 4}, o);
    };
    const std::string model = square(R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0},
                                                           {"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":1},
                                                           {"attributes":{"POSITION":0},"indices":3,"material":2}]}],
      "nodes":[{"mesh":0},{"mesh":0}],
      "materials":[{"pbrMetallicRoughness":{"baseColorFactor":[0.5,0.25,1,0.5],"metallicFactor":0.25,"roughnessFactor":0.75,
                                            "baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":1}},
                    "normalTexture":{"index":1},"emissiveFactor":[1,0.5,0],"emissiveTexture":{"index":0},"alphaMode":"BLEND","doubleSided":true},
                   {"pbrMetallicRoughness":{"baseColorTexture":{"index":2}},"alphaMode":"MASK","alphaCutoff":0.25},
                   {}],
      "textures":[{"source":0,"sampler":0},{"source":1},{"source":2}],
      "samplers":[{"wrapS":33071,"wrapT":33648,"magFilter":9728,"minFilter":9729}],
      "images":[{"uri":"wood.png"},{"uri":"data:image/png;base64,)" + base64("in the file itself") + R"("},{"uri":"data:image/png;base64,)" + base64("broken") + R"(","name":"torn"}],)");
    const auto m = loadGltf(model, from);
    ASSERT_TRUE(m) << m.error();
    const auto& parts = only(*m).parts;
    ASSERT_EQ(parts.size(), 3u);
    const Material& a = *parts[0].material;
    EXPECT_EQ(a.base, (Color{0.5f, 0.25f, 1, 0.5f}));
    EXPECT_FLOAT_EQ(a.metal, 0.25f);
    EXPECT_FLOAT_EQ(a.rough, 0.75f);
    EXPECT_EQ(a.glow, (Color{1, 0.5f, 0}));
    EXPECT_EQ(a.alpha, AlphaMode::Blend);
    EXPECT_TRUE(a.two_sided);
    ASSERT_TRUE(a.base_map && a.metal_rough_map && a.normal_map && a.glow_map);
    EXPECT_EQ(a.base_map, a.glow_map) << "the same picture, as a colour both times: one Texture";
    EXPECT_EQ(a.metal_rough_map, a.normal_map);
    EXPECT_TRUE(a.base_map->options().color);
    EXPECT_FALSE(a.normal_map->options().color);
    EXPECT_EQ(a.base_map->options().wrap_u, Texture::Wrap::Clamp);
    EXPECT_EQ(a.base_map->options().wrap_v, Texture::Wrap::Mirror);
    EXPECT_FALSE(a.base_map->options().smooth);
    EXPECT_FALSE(a.base_map->options().mipmaps);
    EXPECT_TRUE(a.normal_map->options().mipmaps);
    ASSERT_EQ(asked.size(), 3u) << "each picture decoded once";
    EXPECT_EQ(asked[0].first, "the bytes of wood");
    EXPECT_EQ(asked[1].first, "in the file itself");
    // One that can't be read: the material without it; and glTF's own defaults.
    const Material& b = *parts[1].material;
    EXPECT_FALSE(b.base_map);
    EXPECT_EQ(b.base, (Color{1, 1, 1, 1}));
    EXPECT_FLOAT_EQ(b.metal, 1);
    EXPECT_FLOAT_EQ(b.rough, 1);
    EXPECT_EQ(b.alpha, AlphaMode::Cut);
    EXPECT_FLOAT_EQ(b.cut, 0.25f);
    EXPECT_EQ(m->left_out.size(), 1u);   // the torn picture
    // The second node shows the very same shapes and materials.
    EXPECT_EQ(m->root->children()[1]->parts[0].mesh, parts[0].mesh);
    EXPECT_EQ(m->root->children()[1]->parts[0].material, parts[0].material);
    // With nobody to decode pictures: the materials' numbers alone.
    const auto plain = loadGltf(model);
    ASSERT_TRUE(plain) << plain.error();
    EXPECT_FALSE(only(*plain).parts[0].material->base_map);
}

TEST(Gltf, NumbersOfEveryKind) {
    // Places as floats in a row with a gap after each (a stride), picture places as bytes
    // that stand for 0..1, indices as bytes.
    std::string b;
    for (const auto& c : {std::array{0.f, 0.f, 0.f}, std::array{1.f, 0.f, 0.f}, std::array{0.f, 1.f, 0.f}}) {
        put<float>(b, {c[0], c[1], c[2]});
        put<uint32_t>(b, {0xDEADBEEF});
    }
    put<uint8_t>(b, {0, 255, 255, 0, 51, 102});
    put<uint8_t>(b, {0, 1, 2});
    const std::string model = R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":57,"uri":"data:;base64,)" + base64(b) + R"("}],
      "bufferViews":[{"buffer":0,"byteLength":48,"byteStride":16},{"buffer":0,"byteOffset":48,"byteLength":6},{"buffer":0,"byteOffset":54,"byteLength":3}],
      "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},{"bufferView":1,"componentType":5121,"normalized":true,"count":3,"type":"VEC2"},
                   {"bufferView":2,"componentType":5121,"count":3,"type":"SCALAR"}],
      "meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2},{"attributes":{"POSITION":0},"mode":1}]}],"nodes":[{"mesh":0}]})";
    const auto m = loadGltf(model);
    ASSERT_TRUE(m) << m.error();
    ASSERT_EQ(only(*m).parts.size(), 1u);
    const auto v = only(*m).parts[0].mesh->vertices();
    EXPECT_EQ(v[1].at, (Vec3{1, 0, 0}));
    EXPECT_EQ(v[2].at, (Vec3{0, 1, 0}));
    EXPECT_FLOAT_EQ(v[0].v, 1);
    EXPECT_FLOAT_EQ(v[2].u, 0.2f);
    EXPECT_FLOAT_EQ(v[2].v, 0.4f);
    EXPECT_NEAR(v[0].normal.z, 1, 1e-5f);
    ASSERT_EQ(m->left_out.size(), 1u) << "the lines";
}

TEST(Gltf, WhatIsNoModelIsRefused) {
    const auto refused = [](const std::string& bytes, const char* why) {
        const auto m = loadGltf(bytes);
        EXPECT_FALSE(m) << why;
        if (!m) EXPECT_EQ(m.error().find("This model can't be read: "), 0u) << m.error();
    };
    refused("", "nothing");
    refused("hello", "no JSON");
    refused("[1,2]", "not an object");
    refused("{}", "no asset");
    refused(R"({"asset":{"version":"1.0"}})", "glTF 1");
    refused(R"({"asset":{"version":"2.0"},"extensionsRequired":["KHR_draco_mesh_compression"]})", "packed in a way that isn't read");
    refused(std::string(100000, '[') + std::string(100000, ']'), "too deep");
    refused(R"({"asset":{"version":"2.0"},"nodes":[{"children":[0]}],"scenes":[{"nodes":[0]}]})", "a node inside itself");
    refused(R"({"asset":{"version":"2.0"},"nodes":[{"children":[1,1]},{}],"scenes":[{"nodes":[0]}]})", "a node twice");
    refused(R"({"asset":{"version":"2.0"},"nodes":[{}],"scenes":[{"nodes":[7]}]})", "a node that isn't");
    refused(R"({"asset":{"version":"2.0"},"nodes":[{"mesh":3}]})", "a mesh that isn't");
    refused(square().substr(0, 400), "cut short");
    refused(glb("{\"asset\":{\"version\":\"2.0\"}}", "").substr(0, 20), "a .glb cut short");
    const std::string shape = R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":3}]}],"nodes":[{"mesh":0}],)";
    // Numbers that would be read past what there is.
    std::string past = square(shape);
    past.replace(past.find(R"("count":4)"), 9, R"("count":5)");
    refused(past, "more corners than bytes");
    past = square(shape);
    past.replace(past.find(R"("byteOffset":128,"byteLength":12)"), 32, R"("byteOffset":130,"byteLength":12)");
    refused(past, "a view past its buffer");
    past = square(shape);
    past.replace(past.find(R"("byteLength":140)"), 16, R"("byteLength":999)");
    refused(past, "a buffer shorter than it says");
    past = square(shape);
    past.replace(past.find(R"("count":6)"), 9, R"("count":4000000000)");
    refused(past, "more indices than could be");

    // An index past the corners: that shape is left out, the model stays.
    std::string b = squareBytes();
    const uint16_t wrong = 9;
    std::memcpy(&b[130], &wrong, 2);
    const auto m = loadGltf(square(shape, R"(,"uri":"data:;base64,)" + base64(b) + "\""));
    ASSERT_TRUE(m) << m.error();
    EXPECT_TRUE(only(*m).parts.empty());
    EXPECT_EQ(m->left_out.size(), 1u);
    // And every cut of a good file is either read or refused, without harm.
    const std::string good = glb(square(shape, " "), squareBytes());
    for (size_t n = 0; n < good.size(); n += 7) (void)loadGltf(std::string_view{good}.substr(0, n));
    std::string flipped = square();
    for (size_t i = 30; i < flipped.size(); i += 11) {
        std::string f = flipped;
        f[i] = static_cast<char>(f[i] ^ 0x15);
        (void)loadGltf(f);
    }
}

TEST(Gltf, AShapeTakesOnlyItsOwnCorners) {
    // Two shapes with one table of corners between them, as many programs write them: a
    // triangle each of the square's four.
    std::string b = squareBytes();
    const std::string model = R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":140,"uri":"data:;base64,)" + base64(b) + R"("}],
      "bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":96,"byteLength":32},{"buffer":0,"byteOffset":128,"byteLength":12}],
      "accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3"},{"bufferView":1,"componentType":5126,"count":4,"type":"VEC2"},
                   {"bufferView":2,"componentType":5123,"count":3,"type":"SCALAR"},{"bufferView":2,"byteOffset":6,"componentType":5123,"count":3,"type":"SCALAR"}],
      "meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2},{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":3}]}],"nodes":[{"mesh":0}]})";
    const auto m = loadGltf(model);
    ASSERT_TRUE(m) << m.error();
    ASSERT_EQ(only(*m).parts.size(), 2u);
    const std::array<std::array<Vec3, 3>, 2> want{{{Vec3{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}}, {Vec3{-1, -1, 0}, {1, 1, 0}, {-1, 1, 0}}}};
    for (size_t p = 0; p < 2; ++p) {
        const Mesh& mesh = *only(*m).parts[p].mesh;
        ASSERT_EQ(mesh.vertices().size(), 3u) << "not the fourth, which is the other's";
        ASSERT_EQ(mesh.indices().size(), 3u);
        for (size_t i = 0; i < 3; ++i) {
            const Vertex& v = mesh.vertices()[mesh.indices()[i]];
            EXPECT_EQ(v.at, want[p][i]);
            EXPECT_FLOAT_EQ(v.u, (v.at.x + 1) / 2);
            EXPECT_FLOAT_EQ(v.v, (1 - v.at.y) / 2);
            EXPECT_NEAR(v.normal.z, 1, 1e-5f);
        }
    }
}

TEST(Gltf, TheSameNumbersAgainAndAgainComeToAnEnd) {
    // Each shape small enough, all of them together more than is wanted.
    std::string corners(12 * 100'000, '\0');
    std::string shapes;
    for (int i = 0; i < 2000; ++i) shapes += std::string(i ? "," : "") + R"({"attributes":{"POSITION":0}})";
    GltfSource from;
    from.file = [&](std::string_view) { return std::optional{corners}; };
    from.most_bytes = size_t{50} << 20;
    const auto m = loadGltf(R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":1200000,"uri":"c.bin"}],"bufferViews":[{"buffer":0,"byteLength":1200000}],
      "accessors":[{"bufferView":0,"componentType":5126,"count":100000,"type":"VEC3"}],"meshes":[{"primitives":[)" + shapes + R"(]}],"nodes":[{"mesh":0}]})", from);
    ASSERT_FALSE(m);
    EXPECT_NE(m.error().find("too much in it"), std::string::npos) << m.error();
}

TEST(Gltf, NumbersPastAllFloatsAreNone) {
    const auto m = loadGltf(R"({"asset":{"version":"2.0"},"nodes":[{"translation":[1e300,0,0],"scale":[2,2,2],"extensions":{"KHR_lights_punctual":{"light":0}}}],
      "extensions":{"KHR_lights_punctual":{"lights":[{"type":"point","intensity":1e300}]}}})");
    ASSERT_TRUE(m) << m.error();
    EXPECT_EQ(only(*m).move, Vec3{});
    EXPECT_EQ(only(*m).scale, (Vec3{2, 2, 2}));
    ASSERT_TRUE(only(*m).light);
    EXPECT_TRUE(std::isfinite(only(*m).light->power));
}

TEST(Gltf, WhatWeReadMayBeRequired) {
    EXPECT_TRUE(loadGltf(R"({"asset":{"version":"2.0"},"nodes":[{}],"extensionsRequired":["KHR_lights_punctual"]})"));
}

TEST(Gltf, SaysWhatItDoesntShow) {
    const auto m = loadGltf(square(R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"COLOR_0":0},"indices":3,"material":0}]}],
      "materials":[{"extensions":{"KHR_materials_unlit":{}}}],"nodes":[{"mesh":0}],)"));
    ASSERT_TRUE(m) << m.error();
    EXPECT_EQ(only(*m).parts.size(), 1u);
    EXPECT_EQ(m->left_out.size(), 2u) << "its corners' colours, and that no light changes it";
}

namespace {
// A square whose upper two corners go with the second of two bones, that bone 1 up.
std::string bentSquare() {
    std::string b;
    put<float>(b, {-1, 0, 0, 1, 0, 0, 1, 2, 0, -1, 2, 0});                        // places: 48
    put<uint8_t>(b, {0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0});            // bones: 16
    put<uint8_t>(b, {255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0});    // weights: 16
    put<float>(b, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});              // the ways back: 128
    put<float>(b, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -1, 0, 1});
    put<uint16_t>(b, {0, 1, 2, 0, 2, 3});                                          // 12
    return R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":220,"uri":"data:;base64,)" + base64(b) + R"("}],
      "bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":16},{"buffer":0,"byteOffset":64,"byteLength":16},
                     {"buffer":0,"byteOffset":80,"byteLength":128},{"buffer":0,"byteOffset":208,"byteLength":12}],
      "accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3"},{"bufferView":1,"componentType":5121,"count":4,"type":"VEC4"},
                   {"bufferView":2,"componentType":5121,"normalized":true,"count":4,"type":"VEC4"},{"bufferView":3,"componentType":5126,"count":2,"type":"MAT4"},
                   {"bufferView":4,"componentType":5123,"count":6,"type":"SCALAR"}],
      "meshes":[{"primitives":[{"attributes":{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2},"indices":4}]}],
      "skins":[{"joints":[1,2],"inverseBindMatrices":3}],
      "nodes":[{"mesh":0,"skin":0,"name":"cloth"},{"name":"hip","children":[2]},{"name":"knee","translation":[0,1,0]}],
      "scenes":[{"nodes":[0,1]}]})";
}
std::string with(std::string model, const std::string& what, const std::string& now) {
    const size_t at = model.find(what);
    EXPECT_NE(at, std::string::npos) << what;
    return at == std::string::npos ? model : model.replace(at, what.size(), now);
}
}  // namespace

TEST(Gltf, BonesBendItsShapes) {
    const auto m = loadGltf(bentSquare());
    ASSERT_TRUE(m) << m.error();
    EXPECT_TRUE(m->left_out.empty());
    const Node* cloth = m->root->find("cloth");
    Node* knee = m->root->find("knee");
    ASSERT_TRUE(cloth->skin && cloth->skin->bones.size() == 2);
    EXPECT_EQ(cloth->skin->bones[1], knee) << "a bone that comes after what it bends";
    knee->turn = Quat::around({0, 0, 1}, degrees(90));
    Bent bent;
    ASSERT_TRUE(bend(*cloth->parts[0].mesh, *cloth, bent));
    EXPECT_LT(length(bent.vertices[2].at - Vec3{-1, 2, 0}), 1e-5f);
    EXPECT_LT(length(bent.vertices[1].at - Vec3{1, 0, 0}), 1e-5f);
}

TEST(Gltf, BonesThatCantBe) {
    // Refused: what isn't there is named.
    for (const auto& [what, now] : {std::pair{R"("joints":[1,2])", R"("joints":[1,9])"}, {R"("joints":[1,2])", R"("joints":[1,-1])"}, {R"("skin":0)", R"("skin":3)"},
                                    {R"("inverseBindMatrices":3)", R"("inverseBindMatrices":33)"}, {R"("JOINTS_0":1)", R"("JOINTS_0":17)"}})
        EXPECT_FALSE(loadGltf(with(bentSquare(), what, now))) << now;
    // Shown as at rest, and said: too few ways back, ones that are no matrices, a bone out of the scene, none.
    for (const auto& [what, now] : {std::pair{R"("count":2,"type":"MAT4")", R"("count":1,"type":"MAT4")"}, {R"("inverseBindMatrices":3)", R"("inverseBindMatrices":0)"},
                                    {R"("nodes":[0,1]})", R"("nodes":[0]})"}, {R"("joints":[1,2])", R"("joints":[])"}}) {
        const auto m = loadGltf(with(bentSquare(), what, now));
        ASSERT_TRUE(m) << now << ": " << m.error();
        EXPECT_FALSE(m->root->find("cloth")->skin) << now;
        EXPECT_EQ(m->left_out.size(), 1u) << now;
    }
    const auto no_weights = loadGltf(with(bentSquare(), R"(,"WEIGHTS_0":2)", ""));
    ASSERT_TRUE(no_weights);
    EXPECT_TRUE(no_weights->root->find("cloth")->parts[0].mesh->follows().empty());
    EXPECT_EQ(no_weights->left_out.size(), 1u);
    // No ways back: the bones as they are.
    const auto plain = loadGltf(with(bentSquare(), R"(,"inverseBindMatrices":3)", ""));
    ASSERT_TRUE(plain);
    ASSERT_TRUE(plain->root->find("cloth")->skin);
    EXPECT_TRUE(plain->left_out.empty());
}

namespace {
// The square of squareBytes() that can go right and up; an animation takes it there.
std::string changing() {
    std::string b = squareBytes();                                     // 140
    put<float>(b, {1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0});                // 48, at 140
    put<float>(b, {0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0});                // 48, at 188
    put<float>(b, {0, 2});                                             // times: 8, at 236
    put<float>(b, {0, 0, 1, 0.5f});                                    // two looks a time: 16, at 244
    return R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":260,"uri":"data:;base64,)" + base64(b) + R"("}],
      "bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":128,"byteLength":12},{"buffer":0,"byteOffset":140,"byteLength":48},
                     {"buffer":0,"byteOffset":188,"byteLength":48},{"buffer":0,"byteOffset":236,"byteLength":8},{"buffer":0,"byteOffset":244,"byteLength":16}],
      "accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3"},{"bufferView":1,"componentType":5123,"count":6,"type":"SCALAR"},
                   {"bufferView":2,"componentType":5126,"count":4,"type":"VEC3"},{"bufferView":3,"componentType":5126,"count":4,"type":"VEC3"},
                   {"bufferView":4,"componentType":5126,"count":2,"type":"SCALAR"},{"bufferView":5,"componentType":5126,"count":4,"type":"SCALAR"}],
      "meshes":[{"weights":[0.25,0],"primitives":[{"attributes":{"POSITION":0},"indices":1,"targets":[{"POSITION":2},{"POSITION":3}]}]}],
      "nodes":[{"mesh":0,"name":"first"},{"mesh":0,"name":"second","weights":[0,1]}],
      "animations":[{"name":"go","samplers":[{"input":4,"output":5}],"channels":[{"sampler":0,"target":{"node":0,"path":"weights"}}]}]})";
}
}  // namespace

TEST(Gltf, ShapesHaveOtherLooks) {
    const auto m = loadGltf(changing());
    ASSERT_TRUE(m) << m.error();
    EXPECT_TRUE(m->left_out.empty());
    Node* first = m->root->find("first");
    EXPECT_EQ(first->looks, (std::vector<float>{0.25f, 0})) << "the mesh's word";
    EXPECT_EQ(m->root->find("second")->looks, (std::vector<float>{0, 1})) << "the node's own";
    ASSERT_EQ(m->animations.size(), 1u);
    m->animations[0].apply(2, false);
    EXPECT_EQ(first->looks, (std::vector<float>{1, 0.5f}));
    Bent bent;
    ASSERT_TRUE(bend(*first->parts[0].mesh, *first, bent));
    EXPECT_LT(length(bent.vertices[0].at - Vec3{0, -0.5f, 0}), 1e-5f);
    // One that can't be read is said, and the other keeps its place.
    const auto torn = loadGltf(with(changing(), R"({"POSITION":2})", R"({"POSITION":1})"));
    ASSERT_TRUE(torn) << torn.error();
    EXPECT_EQ(torn->left_out.size(), 1u);
    EXPECT_EQ(torn->root->find("first")->parts[0].mesh->looks()[1].move[0], (Vec3{0, 1, 0}));
    EXPECT_FALSE(loadGltf(with(changing(), R"({"POSITION":2})", R"({"POSITION":20})")));
    // Not a number for each look each time.
    const auto few = loadGltf(with(changing(), R"("count":4,"type":"SCALAR")", R"("count":3,"type":"SCALAR")"));
    ASSERT_TRUE(few);
    EXPECT_TRUE(few->animations.empty());
    EXPECT_EQ(few->left_out.size(), 1u);
}
