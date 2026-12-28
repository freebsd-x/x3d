#pragma once
// Models from glTF 2.0 files (.gltf and .glb): their shapes, what they're made of and how
// they're put together, as nodes for a Scene. Our own reader; nothing is trusted of a file.
#include "x3d/scene.h"

#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fbx::x3d {

// Where what a model names besides itself comes from. (x3d_view/texture_file.h's
// loadGltfFile() gives both for a file on the disk.)
struct GltfSource {
    // Another file (its numbers, a picture), by the name the model has for it, relative to
    // the model. Not set, or nothing returned: the model does without, if it can.
    std::function<std::optional<std::string>(std::string_view name)> file;
    // A picture file's bytes as a Texture. Not set: its materials have no pictures.
    std::function<std::shared_ptr<const Texture>(std::string_view bytes, const Texture::Options&)> picture;
    // The most memory its shapes and movements may take together: one that needs more is refused.
    size_t most_bytes = size_t{2} << 30;
};

struct Model {
    // Its scene under one node, to add() to a Scene's tree. Cameras and lamps come with it;
    // the Scene uses a camera only if it's told to.
    std::unique_ptr<Node> root;
    // How it moves, if it does: each for the nodes under `root`, by name as the file has it.
    // Good as long as those nodes are (see Animation::Track::node).
    std::vector<Animation> animations;
    // What it has that isn't shown as the file means it, each said once ("lines and points",
    // "a picture that can't be read: wood.png"). Empty: all of it is there.
    std::vector<std::string> left_out;
};

// `bytes`: the whole .gltf or .glb file. An error says what's wrong with it.
// Read: triangles with normals, tangents and one set of picture places (made where the
// file has none), 8/16/32-bit indices, materials with all four pictures and their
// samplers, see-through, cut-out and two-sided ones, nodes placed by parts or by a matrix,
// cameras, lamps (KHR_lights_punctual), animations of nodes' places, turns and sizes,
// shapes bent by bones (skins; four bones to a corner), shapes with other looks (morph
// targets) and the animations of both.
// Not yet: sparse accessors, extensions that pack shapes or pictures.
[[nodiscard]] std::expected<Model, std::string> loadGltf(std::string_view bytes, const GltfSource& from = {});

}  // namespace fbx::x3d
