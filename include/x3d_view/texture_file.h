#pragma once
// Materials' pictures from picture files: PNG and JPEG, by the decoders the toolkit has.
#include "x3d/scene.h"

#include <string>
#include <string_view>

namespace fbx::x3d {

// A picture file's bytes as a Texture. Null if they're neither PNG nor JPEG, are broken, or
// the picture is larger than a Texture can be. A JPEG is turned as its camera says.
[[nodiscard]] std::shared_ptr<const Texture> textureFromBytes(std::string_view bytes, Texture::Options options = {});
// The same of a file. Null too if it can't be read or is over 256 MB.
[[nodiscard]] std::shared_ptr<const Texture> textureFromFile(const std::string& path, Texture::Options options = {});

}  // namespace fbx::x3d
