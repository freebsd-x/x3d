#include "x3d_view/texture_file.h"

#include "xrender/image_decoder.h"

#include <cstdio>
#include <algorithm>
#include <memory>
#include <optional>

namespace fbx::x3d {

std::shared_ptr<const Texture> textureFromBytes(std::string_view bytes, Texture::Options options) {
    auto picture = fbx::xrender::ImageDecoder::decodeBytes(std::string{bytes});
    if (!picture) return nullptr;
    return Texture::make(picture->width_, picture->height_, std::move(picture->pixels_), options);
}

namespace {
std::optional<std::string> read(const std::string& path, size_t most) {
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> f{std::fopen(path.c_str(), "rbe"), &std::fclose};
    if (!f) return std::nullopt;
    std::string bytes;
    char some[1 << 16];
    for (size_t n; (n = std::fread(some, 1, sizeof some, f.get())) > 0;) {
        if (bytes.size() + n > most) return std::nullopt;
        bytes.append(some, n);
    }
    if (std::ferror(f.get())) return std::nullopt;
    return bytes;
}
}  // namespace

std::shared_ptr<const Texture> textureFromFile(const std::string& path, Texture::Options options) {
    const auto bytes = read(path, size_t{256} << 20);
    return bytes ? textureFromBytes(*bytes, options) : nullptr;
}

std::expected<Model, std::string> loadGltfFile(const std::string& path) {
    const auto bytes = read(path, size_t{1} << 30);
    if (!bytes) return std::unexpected(std::string{"This model can't be read: the file can't be opened, or is over 1 GB."});
    const size_t slash = path.rfind('/');
    const std::string folder = slash == std::string::npos ? std::string{} : path.substr(0, slash + 1);
    GltfSource from;
    from.file = [&folder](std::string_view name) -> std::optional<std::string> {
        // A plain name under the model's folder: no way up or out of it, no other scheme.
        if (name.empty() || name.front() == '/' || name.find(':') != std::string_view::npos || name.find('\\') != std::string_view::npos ||
            name.find('\0') != std::string_view::npos)
            return std::nullopt;
        for (size_t at = 0; at <= name.size();) {
            const size_t end = std::min(name.find('/', at), name.size());
            if (name.substr(at, end - at) == "..") return std::nullopt;
            at = end + 1;
        }
        return read(folder + std::string{name}, size_t{1} << 30);
    };
    from.picture = [](std::string_view picture, const Texture::Options& o) { return textureFromBytes(picture, o); };
    return loadGltf(*bytes, from);
}

}  // namespace fbx::x3d
