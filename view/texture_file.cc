#include "x3d_view/texture_file.h"

#include "xrender/image_decoder.h"

#include <cstdio>
#include <memory>

namespace fbx::x3d {

std::shared_ptr<const Texture> textureFromBytes(std::string_view bytes, Texture::Options options) {
    auto picture = fbx::xrender::ImageDecoder::decodeBytes(std::string{bytes});
    if (!picture) return nullptr;
    return Texture::make(picture->width_, picture->height_, std::move(picture->pixels_), options);
}

std::shared_ptr<const Texture> textureFromFile(const std::string& path, Texture::Options options) {
    constexpr size_t kMost = size_t{256} << 20;
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> f{std::fopen(path.c_str(), "rbe"), &std::fclose};
    if (!f) return nullptr;
    std::string bytes;
    char some[1 << 16];
    for (size_t n; (n = std::fread(some, 1, sizeof some, f.get())) > 0;) {
        if (bytes.size() + n > kMost) return nullptr;
        bytes.append(some, n);
    }
    if (std::ferror(f.get())) return nullptr;
    return textureFromBytes(bytes, options);
}

}  // namespace fbx::x3d
