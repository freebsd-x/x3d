#include "x3d/gltf.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <array>
#include <limits>
#include <map>
#include <new>
#include <stdexcept>
#include <set>

namespace fbx::x3d {

namespace {

struct Bad {
    std::string what;
};

// ── JSON ─────────────────────────────────────────────────────────────────────

struct Json {
    enum class Kind : uint8_t { Null, Bool, Number, Text, List, Object };
    Kind kind = Kind::Null;
    bool yes = false;
    double number = 0;
    std::string text;
    std::vector<Json> list;
    std::vector<std::pair<std::string, Json>> members;

    const Json* get(std::string_view key) const {
        if (kind != Kind::Object) return nullptr;
        for (const auto& m : members)
            if (m.first == key) return &m.second;
        return nullptr;
    }
    // A whole number from 0 up that an index or a size can be, or nothing.
    std::optional<size_t> index(std::string_view key) const {
        const Json* j = get(key);
        if (!j || j->kind != Kind::Number || !(j->number >= 0) || j->number > 4e9 || j->number != std::floor(j->number)) return std::nullopt;
        return static_cast<size_t>(j->number);
    }
    // Can it be a float? (1e300 is a number, but none of ours: it would be an infinity.)
    bool fits() const { return kind == Kind::Number && std::abs(number) <= static_cast<double>(std::numeric_limits<float>::max()); }
    float number_or(std::string_view key, float otherwise) const {
        const Json* j = get(key);
        return j && j->fits() ? static_cast<float>(j->number) : otherwise;
    }
    std::string_view text_of(std::string_view key) const {
        const Json* j = get(key);
        return j && j->kind == Kind::Text ? std::string_view{j->text} : std::string_view{};
    }
    // `n` numbers of a list, or nothing if it isn't one of just that many.
    template <size_t N>
    std::optional<std::array<float, N>> numbers(std::string_view key) const {
        const Json* j = get(key);
        if (!j || j->kind != Kind::List || j->list.size() != N) return std::nullopt;
        std::array<float, N> out;
        for (size_t i = 0; i < N; ++i) {
            if (!j->list[i].fits()) return std::nullopt;
            out[i] = static_cast<float>(j->list[i].number);
        }
        return out;
    }
    std::span<const Json> items(std::string_view key) const {
        const Json* j = get(key);
        return j && j->kind == Kind::List ? std::span<const Json>{j->list} : std::span<const Json>{};
    }
};

class JsonReader {
public:
    explicit JsonReader(std::string_view text) : s_(text) {}
    Json whole() {
        Json j = value(0);
        blank();
        if (at_ != s_.size()) throw Bad{"its text goes on after its end"};
        return j;
    }

private:
    static constexpr int kDeepest = 64;
    static constexpr size_t kMostValues = 20'000'000;

    void blank() {
        while (at_ < s_.size() && (s_[at_] == ' ' || s_[at_] == '\n' || s_[at_] == '\r' || s_[at_] == '\t')) ++at_;
    }
    bool take(char c) {
        blank();
        if (at_ < s_.size() && s_[at_] == c) return ++at_, true;
        return false;
    }
    void word(std::string_view w) {
        if (s_.substr(at_, w.size()) != w) throw Bad{"its text isn't JSON"};
        at_ += w.size();
    }
    Json value(int depth) {
        if (depth > kDeepest) throw Bad{"its text is nested too deep"};
        if (++values_ > kMostValues) throw Bad{"its text has too much in it"};
        blank();
        if (at_ >= s_.size()) throw Bad{"its text ends too soon"};
        Json j;
        const char c = s_[at_];
        if (c == '{') {
            ++at_;
            j.kind = Json::Kind::Object;
            if (take('}')) return j;
            do {
                blank();
                std::string key = string();
                if (!take(':')) throw Bad{"its text isn't JSON"};
                j.members.emplace_back(std::move(key), value(depth + 1));
            } while (take(','));
            if (!take('}')) throw Bad{"its text isn't JSON"};
        } else if (c == '[') {
            ++at_;
            j.kind = Json::Kind::List;
            if (take(']')) return j;
            do j.list.push_back(value(depth + 1));
            while (take(','));
            if (!take(']')) throw Bad{"its text isn't JSON"};
        } else if (c == '"') {
            j.kind = Json::Kind::Text;
            j.text = string();
        } else if (c == 't') {
            word("true");
            j.kind = Json::Kind::Bool;
            j.yes = true;
        } else if (c == 'f') {
            word("false");
            j.kind = Json::Kind::Bool;
        } else if (c == 'n') {
            word("null");
        } else {
            size_t end = at_;
            while (end < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[end])) || s_[end] == '-' || s_[end] == '+' || s_[end] == '.' || s_[end] == 'e' || s_[end] == 'E')) ++end;
            if (end == at_ || end - at_ > 64) throw Bad{"its text isn't JSON"};
            char copy[65];
            std::memcpy(copy, s_.data() + at_, end - at_);
            copy[end - at_] = 0;
            char* stop = nullptr;
            j.number = std::strtod(copy, &stop);
            if (stop != copy + (end - at_)) throw Bad{"its text isn't JSON"};
            j.kind = Json::Kind::Number;
            at_ = end;
        }
        return j;
    }
    unsigned hex4() {
        if (at_ + 4 > s_.size()) throw Bad{"its text ends too soon"};
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[at_++];
            v = v * 16 + static_cast<unsigned>(c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : throw Bad{"its text isn't JSON"});
        }
        return v;
    }
    std::string string() {
        if (at_ >= s_.size() || s_[at_] != '"') throw Bad{"its text isn't JSON"};
        ++at_;
        std::string out;
        for (;;) {
            if (at_ >= s_.size()) throw Bad{"its text ends too soon"};
            const char c = s_[at_++];
            if (c == '"') return out;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (at_ >= s_.size()) throw Bad{"its text ends too soon"};
            const char e = s_[at_++];
            if (e == 'n') out += '\n';
            else if (e == 't') out += '\t';
            else if (e == 'r') out += '\r';
            else if (e == 'b') out += '\b';
            else if (e == 'f') out += '\f';
            else if (e == 'u') {
                unsigned code = hex4();
                if (code >= 0xD800 && code < 0xDC00 && s_.substr(at_, 2) == "\\u") {   // the first of a pair
                    at_ += 2;
                    const unsigned low = hex4();
                    code = low >= 0xDC00 && low < 0xE000 ? 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00) : 0xFFFD;
                } else if (code >= 0xD800 && code < 0xE000) code = 0xFFFD;
                if (code < 0x80) out += static_cast<char>(code);
                else if (code < 0x800) (out += static_cast<char>(0xC0 | code >> 6)) += static_cast<char>(0x80 | (code & 0x3F));
                else if (code < 0x10000) ((out += static_cast<char>(0xE0 | code >> 12)) += static_cast<char>(0x80 | (code >> 6 & 0x3F))) += static_cast<char>(0x80 | (code & 0x3F));
                else (((out += static_cast<char>(0xF0 | code >> 18)) += static_cast<char>(0x80 | (code >> 12 & 0x3F))) += static_cast<char>(0x80 | (code >> 6 & 0x3F))) += static_cast<char>(0x80 | (code & 0x3F));
            } else out += e;   // \" \\ \/
        }
    }

    std::string_view s_;
    size_t at_ = 0, values_ = 0;
};

// ── the bytes it names ───────────────────────────────────────────────────────

std::optional<std::string> fromBase64(std::string_view text) {
    std::string out;
    out.reserve(text.size() / 4 * 3);
    unsigned held = 0;
    int bits = 0;
    for (const char c : text) {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+' || c == '-') v = 62;
        else if (c == '/' || c == '_') v = 63;
        else if (c == '=' || c == '\n' || c == '\r') continue;
        else return std::nullopt;
        held = held << 6 | static_cast<unsigned>(v);
        if ((bits += 6) >= 8) out += static_cast<char>(held >> (bits -= 8) & 0xFF);
    }
    return out;
}

std::string unescaped(std::string_view uri) {   // %20 and its like
    std::string out;
    for (size_t i = 0; i < uri.size(); ++i) {
        const auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
        if (uri[i] == '%' && i + 2 < uri.size() && hex(uri[i + 1]) >= 0 && hex(uri[i + 2]) >= 0) {
            out += static_cast<char>(hex(uri[i + 1]) * 16 + hex(uri[i + 2]));
            i += 2;
        } else out += uri[i];
    }
    return out;
}

uint32_t le32(std::string_view b, size_t at) {
    uint32_t v;
    std::memcpy(&v, b.data() + at, 4);
    return v;   // (the machines we run on are little-endian, as the file is)
}

// ── a model ──────────────────────────────────────────────────────────────────

class Reader {
public:
    Reader(std::string_view bytes, const GltfSource& from) : from_(from) {
        if (bytes.size() >= 12 && bytes.substr(0, 4) == "glTF") {
            if (le32(bytes, 4) != 2) throw Bad{"it's glTF of a version other than 2"};
            const size_t whole = std::min<size_t>(le32(bytes, 8), bytes.size());
            std::string_view text;
            for (size_t at = 12; at + 8 <= whole;) {
                const size_t size = le32(bytes, at);
                const uint32_t kind = le32(bytes, at + 4);
                if (size > whole - at - 8) throw Bad{"it ends too soon"};
                if (kind == 0x4E4F534A && text.empty()) text = bytes.substr(at + 8, size);
                else if (kind == 0x004E4942 && !own_) own_ = bytes.substr(at + 8, size);
                at += 8 + (size + 3) / 4 * 4;
            }
            if (text.empty()) throw Bad{"it has no description in it"};
            doc_ = JsonReader(text).whole();
        } else {
            doc_ = JsonReader(bytes).whole();
        }
        if (doc_.kind != Json::Kind::Object) throw Bad{"its text isn't a model's"};
        const Json* asset = doc_.get("asset");
        if (!asset || asset->text_of("version").substr(0, 2) != "2.") throw Bad{"it isn't glTF 2"};
        for (const Json& need : doc_.items("extensionsRequired"))
            if (need.kind == Json::Kind::Text && need.text != "KHR_lights_punctual") throw Bad{"it needs \"" + need.text.substr(0, 60) + "\", which isn't read"};
    }

    Model model() {
        Model m;
        m.root = std::make_unique<Node>();
        const auto nodes = doc_.items("nodes");
        if (nodes.size() > kMostNodes) throw Bad{"it has too many nodes"};
        std::vector<size_t> roots;
        const auto scenes = doc_.items("scenes");
        if (!scenes.empty()) {
            const size_t which = doc_.index("scene").value_or(0);
            if (which >= scenes.size()) throw Bad{"its scene isn't one of its scenes"};
            m.root->name = std::string{scenes[which].text_of("name")};
            for (const Json& r : scenes[which].items("nodes")) roots.push_back(asIndex(r, nodes.size(), "node"));
        } else {   // (no scene: every node that's nobody's child)
            std::set<size_t> children;
            for (const Json& n : nodes)
                for (const Json& c : n.items("children")) children.insert(asIndex(c, nodes.size(), "node"));
            for (size_t i = 0; i < nodes.size(); ++i)
                if (!children.contains(i)) roots.push_back(i);
        }
        used_.assign(nodes.size(), false);
        made_.assign(nodes.size(), nullptr);
        for (const size_t r : roots) build(*m.root, r, 0);
        for (const auto& [node, which] : skinned_) node->skin = skin(which);   // (its bones may come after it)
        for (const Json& a : doc_.items("animations")) {
            Animation made = animation(a);
            if (!made.tracks.empty()) m.animations.push_back(std::move(made));
        }
        m.left_out.assign(left_out_.begin(), left_out_.end());
        return m;
    }

private:
    static constexpr size_t kMostNodes = 200'000, kMostVertices = 50'000'000;
    static constexpr int kDeepest = 128;
    static constexpr size_t kMostBones = 4096;   // in one skin
    // A small file can name the same numbers again and again, each time for a shape of its own.
    void making(size_t count, size_t each) {
        if (count > (from_.most_bytes - made_bytes_) / each) throw Bad{"it has too much in it"};
        made_bytes_ += count * each;
    }

    static size_t asIndex(const Json& j, size_t count, const char* what) {
        if (j.kind != Json::Kind::Number || !(j.number >= 0) || j.number != std::floor(j.number) || j.number >= static_cast<double>(count))
            throw Bad{std::string{"it names a "} + what + " it hasn't"};
        return static_cast<size_t>(j.number);
    }
    void leftOut(std::string what) {
        if (left_out_.size() < 64) left_out_.insert(std::move(what));
    }

    // ── bytes ──
    const std::string_view* buffer(size_t i) {
        const auto all = doc_.items("buffers");
        if (i >= all.size()) throw Bad{"it names a buffer it hasn't"};
        if (const auto it = buffers_.find(i); it != buffers_.end()) return it->second ? &*it->second : nullptr;
        std::optional<std::string_view> got;
        const std::string_view uri = all[i].text_of("uri");
        if (uri.empty()) {
            if (i == 0 && own_) got = *own_;
        } else if (auto bytes = named(uri)) {
            kept_.push_back(std::make_unique<std::string>(std::move(*bytes)));
            got = *kept_.back();
        }
        if (got) {
            const size_t says = all[i].index("byteLength").value_or(0);
            if (says > got->size()) throw Bad{"one of its buffers is shorter than it says"};
            got = got->substr(0, says);
        } else leftOut("numbers in a file that isn't there: " + std::string{uri.substr(0, 80)});
        const auto& kept = buffers_.emplace(i, got).first->second;
        return kept ? &*kept : nullptr;
    }
    // What a uri stands for: its own bytes if it's a data: one, another file's otherwise.
    std::optional<std::string> named(std::string_view uri) {
        if (uri.substr(0, 5) == "data:") {
            const size_t comma = uri.find(',');
            if (comma == std::string_view::npos || uri.substr(0, comma).find(";base64") == std::string_view::npos) return std::nullopt;
            return fromBase64(uri.substr(comma + 1));
        }
        if (!from_.file) return std::nullopt;
        return from_.file(unescaped(uri));
    }
    std::optional<std::string_view> view(size_t i, size_t& stride) {
        const auto all = doc_.items("bufferViews");
        if (i >= all.size()) throw Bad{"it names a buffer view it hasn't"};
        const auto which = all[i].index("buffer");
        if (!which) throw Bad{"one of its buffer views has no buffer"};
        const std::string_view* b = buffer(*which);
        if (!b) return std::nullopt;
        const size_t at = all[i].index("byteOffset").value_or(0), size = all[i].index("byteLength").value_or(0);
        if (at > b->size() || size > b->size() - at) throw Bad{"one of its buffer views goes past its buffer"};
        stride = all[i].index("byteStride").value_or(0);
        return b->substr(at, size);
    }

    // An accessor's numbers where they are in the file, looked over: every one is there.
    struct Numbers {
        const char* first;
        size_t n, stride, each, type;
        bool normalized;
    };
    // Nothing: it isn't there, or hasn't `parts` numbers to an element.
    std::optional<Numbers> numbersOf(std::optional<size_t> accessor, size_t parts) {
        if (!accessor) return {};
        const auto all = doc_.items("accessors");
        if (*accessor >= all.size()) throw Bad{"it names an accessor it hasn't"};
        const Json& a = all[*accessor];
        static const std::map<std::string_view, size_t> kParts{{"SCALAR", 1}, {"VEC2", 2}, {"VEC3", 3}, {"VEC4", 4}, {"MAT4", 16}};
        const auto it = kParts.find(a.text_of("type"));
        if (it == kParts.end()) return {};
        const size_t has = it->second;
        if (has < parts) return {};
        if (a.get("sparse")) return leftOut("numbers given as changes to others (sparse)"), std::nullopt;
        const auto bv = a.index("bufferView");
        if (!bv) return {};
        size_t stride = 0;
        const auto bytes = view(*bv, stride);
        if (!bytes) return {};
        const size_t type = a.index("componentType").value_or(0);
        const size_t each = type == 5126 || type == 5125 ? 4 : type == 5123 || type == 5122 ? 2 : type == 5121 || type == 5120 ? 1 : 0;
        if (!each) throw Bad{"one of its accessors has numbers of no known kind"};
        const size_t element = each * has, n = a.index("count").value_or(0), at = a.index("byteOffset").value_or(0);
        if (!stride) stride = element;
        if (stride < element || n > kMostVertices) throw Bad{"one of its accessors can't be"};
        if (n && (at > bytes->size() || element > bytes->size() - at || (n - 1) > (bytes->size() - at - element) / stride)) throw Bad{"one of its accessors goes past its buffer"};
        if (!n) return {};
        return Numbers{bytes->data() + at, n, stride, each, type, a.get("normalized") && a.get("normalized")->yes};
    }
    // Them as floats, `parts` to an element (whole numbers that stand for 0..1 or -1..1 made
    // so): of all the elements, or of `only` those.
    static std::vector<float> floats(const Numbers& of, size_t parts, const std::vector<uint32_t>* only = nullptr) {
        const auto [first, all, stride, each, type, normalized] = of;
        const size_t n = only ? only->size() : all;
        std::vector<float> out(n * parts);
        for (size_t i = 0; i < n; ++i)
            for (size_t p = 0; p < parts; ++p) {
                const char* from = first + (only ? (*only)[i] : i) * stride + p * each;
                float v = 0;
                if (type == 5126) std::memcpy(&v, from, 4);
                else if (type == 5125) { uint32_t u; std::memcpy(&u, from, 4); v = static_cast<float>(u); }
                else if (type == 5123) { uint16_t u; std::memcpy(&u, from, 2); v = normalized ? static_cast<float>(u) / 65535.0f : static_cast<float>(u); }
                else if (type == 5122) { int16_t s; std::memcpy(&s, from, 2); v = normalized ? std::max(static_cast<float>(s) / 32767.0f, -1.0f) : static_cast<float>(s); }
                else if (type == 5121) { const auto u = static_cast<uint8_t>(*from); v = normalized ? static_cast<float>(u) / 255.0f : static_cast<float>(u); }
                else { const auto s = static_cast<int8_t>(*from); v = normalized ? std::max(static_cast<float>(s) / 127.0f, -1.0f) : static_cast<float>(s); }
                out[i * parts + p] = v;
            }
        return out;
    }
    std::vector<float> floats(std::optional<size_t> accessor, size_t parts, size_t& count) {
        const auto of = numbersOf(accessor, parts);
        count = of ? of->n : 0;
        if (!of) return {};
        making(of->n, parts * sizeof(float));
        return floats(*of, parts);
    }
    // An accessor of whole numbers: a shape's indices.
    std::optional<std::vector<uint32_t>> wholes(size_t accessor) {
        const auto all = doc_.items("accessors");
        if (accessor >= all.size()) throw Bad{"it names an accessor it hasn't"};
        const Json& a = all[accessor];
        const size_t type = a.index("componentType").value_or(0);
        const size_t each = type == 5125 ? 4 : type == 5123 ? 2 : type == 5121 ? 1 : 0;
        if (!each || a.text_of("type") != "SCALAR") throw Bad{"one of its shapes' indices aren't whole numbers"};
        const auto bv = a.index("bufferView");
        if (!bv || a.get("sparse")) return std::nullopt;
        size_t stride = 0;
        const auto bytes = view(*bv, stride);
        if (!bytes) return std::nullopt;
        if (!stride) stride = each;
        const size_t n = a.index("count").value_or(0), at = a.index("byteOffset").value_or(0);
        if (stride < each || n > kMostVertices * 3) throw Bad{"one of its accessors can't be"};
        if (n && (at > bytes->size() || each > bytes->size() - at || (n - 1) > (bytes->size() - at - each) / stride)) throw Bad{"one of its accessors goes past its buffer"};
        std::vector<uint32_t> out(n);
        for (size_t i = 0; i < n; ++i) {
            const char* from = bytes->data() + at + i * stride;
            if (each == 4) std::memcpy(&out[i], from, 4);
            else if (each == 2) { uint16_t u; std::memcpy(&u, from, 2); out[i] = u; }
            else out[i] = static_cast<uint8_t>(*from);
        }
        return out;
    }

    // ── pictures and materials ──
    std::shared_ptr<const Texture> picture(const Json* info, bool color) {
        if (!info || !from_.picture) return nullptr;
        const auto which = info->index("index");
        const auto textures = doc_.items("textures");
        if (!which || *which >= textures.size()) throw Bad{"it names a texture it hasn't"};
        if (info->index("texCoord").value_or(0) != 0) leftOut("a picture laid by a second set of places (drawn by the first)");
        if (const Json* e = info->get("extensions"); e && e->get("KHR_texture_transform")) leftOut("a picture moved, turned or sized on its shape (drawn as it is)");
        const auto key = std::pair{*which, color};
        if (const auto it = pictures_.find(key); it != pictures_.end()) return it->second;
        std::shared_ptr<const Texture> made;
        const Json& t = textures[*which];
        const auto source = t.index("source");
        const auto images = doc_.items("images");
        if (!source) leftOut("a picture of a kind that isn't read");
        else if (*source >= images.size()) throw Bad{"it names a picture it hasn't"};
        else {
            Texture::Options o{.color = color};
            if (const auto s = t.index("sampler")) {
                const auto samplers = doc_.items("samplers");
                if (*s >= samplers.size()) throw Bad{"it names a sampler it hasn't"};
                const auto wrap = [](size_t w) { return w == 33071 ? Texture::Wrap::Clamp : w == 33648 ? Texture::Wrap::Mirror : Texture::Wrap::Repeat; };
                o.wrap_u = wrap(samplers[*s].index("wrapS").value_or(10497));
                o.wrap_v = wrap(samplers[*s].index("wrapT").value_or(10497));
                o.smooth = samplers[*s].index("magFilter").value_or(9729) != 9728;
                const size_t min = samplers[*s].index("minFilter").value_or(9987);
                o.mipmaps = min != 9728 && min != 9729;
            }
            const Json& image = images[*source];
            std::optional<std::string> file;
            std::string_view bytes;
            if (const auto bv = image.index("bufferView")) {
                size_t stride = 0;
                if (const auto v = view(*bv, stride)) bytes = *v;
            } else if (const std::string_view uri = image.text_of("uri"); !uri.empty()) {
                if ((file = named(uri))) bytes = *file;
            }
            if (!bytes.empty()) made = from_.picture(bytes, o);
            if (!made) leftOut("a picture that can't be read: " + std::string{image.text_of(image.get("uri") && image.text_of("uri").substr(0, 5) != "data:" ? "uri" : "name").substr(0, 80)});
        }
        return pictures_.emplace(key, std::move(made)).first->second;
    }
    std::shared_ptr<const Material> material(std::optional<size_t> which) {
        if (!which) return nullptr;
        const auto all = doc_.items("materials");
        if (*which >= all.size()) throw Bad{"it names a material it hasn't"};
        if (const auto it = materials_.find(*which); it != materials_.end()) return it->second;
        const Json& j = all[*which];
        Material m{.base = {1, 1, 1, 1}, .metal = 1, .rough = 1};
        if (const Json* pbr = j.get("pbrMetallicRoughness")) {
            if (const auto c = pbr->numbers<4>("baseColorFactor")) m.base = {(*c)[0], (*c)[1], (*c)[2], (*c)[3]};
            m.metal = pbr->number_or("metallicFactor", 1);
            m.rough = pbr->number_or("roughnessFactor", 1);
            m.base_map = picture(pbr->get("baseColorTexture"), true);
            m.metal_rough_map = picture(pbr->get("metallicRoughnessTexture"), false);
        }
        m.normal_map = picture(j.get("normalTexture"), false);
        if (const Json* n = j.get("normalTexture"); n && n->number_or("scale", 1) != 1) leftOut("a normal map made stronger or weaker (drawn as it is)");
        if (const auto c = j.numbers<3>("emissiveFactor")) m.glow = {(*c)[0], (*c)[1], (*c)[2]};
        m.glow_map = picture(j.get("emissiveTexture"), true);
        if (j.get("occlusionTexture")) leftOut("shade kept in a picture (occlusion)");
        if (const Json* e = j.get("extensions"); e && e->get("KHR_materials_unlit")) leftOut("a material that no light changes (drawn lit)");
        const std::string_view alpha = j.text_of("alphaMode");
        if (alpha == "BLEND") m.alpha = AlphaMode::Blend;
        else if (alpha == "MASK") {
            m.alpha = AlphaMode::Cut;
            m.cut = j.number_or("alphaCutoff", 0.5f);
        }
        m.two_sided = j.get("doubleSided") && j.get("doubleSided")->yes;
        return materials_.emplace(*which, std::make_shared<const Material>(std::move(m))).first->second;
    }

    // ── shapes ──
    const std::vector<Part>& parts(size_t which) {
        const auto all = doc_.items("meshes");
        if (which >= all.size()) throw Bad{"it names a mesh it hasn't"};
        if (const auto it = meshes_.find(which); it != meshes_.end()) return it->second;
        std::vector<Part> out;
        for (const Json& p : all[which].items("primitives")) {
            if (p.index("mode").value_or(4) != 4) {
                leftOut("lines, points, strips and fans");
                continue;
            }
            const Json* attributes = p.get("attributes");
            if (!attributes) continue;
            if (attributes->get("COLOR_0")) leftOut("colours given to a shape's corners");
            const auto places = numbersOf(attributes->index("POSITION"), 3);
            if (!places) continue;
            size_t n = places->n;
            std::vector<uint32_t> indices;
            if (const auto i = p.index("indices")) {
                auto got = wholes(*i);
                if (!got) continue;
                indices = std::move(*got);
            } else {
                indices.resize(n);
                for (size_t i = 0; i < n; ++i) indices[i] = static_cast<uint32_t>(i);
            }
            indices.resize(indices.size() / 3 * 3);
            // Many shapes often have one table of corners between them: each gets only its own.
            std::vector<uint32_t> own;
            if (std::any_of(indices.begin(), indices.end(), [&](uint32_t i) { return i >= n; })) {
                leftOut("a shape whose numbers can't be");
                continue;
            }
            constexpr uint32_t kNone = ~0u;
            if (own_at_.size() < n) own_at_.resize(n, kNone);
            for (const uint32_t i : indices)
                if (own_at_[i] == kNone) own_at_[i] = static_cast<uint32_t>(own.size()), own.push_back(i);
            const bool some = own.size() < n;
            if (some)
                for (uint32_t& i : indices) i = own_at_[i];
            for (const uint32_t i : own) own_at_[i] = kNone;
            const size_t whole = n;
            if (some) n = own.size();
            making(n, sizeof(Vertex));
            making(indices.size(), sizeof(uint32_t));
            const auto read = [&](const char* what, size_t parts, const Json* in = nullptr) {
                const auto of = numbersOf((in ? in : attributes)->index(what), parts);
                return of && of->n == whole ? floats(*of, parts, some ? &own : nullptr) : std::vector<float>{};
            };
            const std::vector<float> at = read("POSITION", 3), normal = read("NORMAL", 3), uv = read("TEXCOORD_0", 2), tangent = read("TANGENT", 4);
            const bool has_normals = !normal.empty(), has_uv = !uv.empty(), has_tangents = !tangent.empty() && has_normals;
            std::vector<Vertex> v(n);
            for (size_t i = 0; i < n; ++i) {
                v[i].at = {at[i * 3], at[i * 3 + 1], at[i * 3 + 2]};
                if (has_normals) v[i].normal = normalize(Vec3{normal[i * 3], normal[i * 3 + 1], normal[i * 3 + 2]}, {0, 1, 0});
                if (has_uv && std::isfinite(uv[i * 2]) && std::isfinite(uv[i * 2 + 1])) v[i].u = uv[i * 2], v[i].v = uv[i * 2 + 1];
                if (has_tangents) {   // (one that's no number: none, and the surface's own normal is used there)
                    const Vec3 t{tangent[i * 4], tangent[i * 4 + 1], tangent[i * 4 + 2]};
                    const Vec3 along = finite(t) ? t : Vec3{};
                    v[i].tangent = {along.x, along.y, along.z, tangent[i * 4 + 3] < 0 ? -1.0f : 1.0f};
                }
            }
            if (!has_normals) {   // each corner faces as its triangles do, the larger the more
                std::vector<Vec3> sum(n);
                for (size_t i = 0; i + 2 < indices.size(); i += 3) {
                    const uint32_t a = indices[i], b = indices[i + 1], c = indices[i + 2];
                    if (a >= n || b >= n || c >= n) continue;
                    const Vec3 face = cross(v[b].at - v[a].at, v[c].at - v[a].at);
                    if (!finite(face)) continue;
                    for (const uint32_t k : {a, b, c}) sum[k] = sum[k] + face;
                }
                for (size_t i = 0; i < n; ++i) v[i].normal = normalize(sum[i], {0, 1, 0});
            }
            if (!has_tangents && has_uv) addTangents(v, indices);
            std::vector<Follows> follows;
            if (attributes->get("JOINTS_0")) {
                const std::vector<float> bone = read("JOINTS_0", 4), weight = read("WEIGHTS_0", 4);
                if (bone.empty() || weight.empty()) leftOut("bones that can't be: their shapes as they are at rest");
                else {
                    making(n, sizeof(Follows));
                    follows.resize(n);
                    for (size_t i = 0; i < n; ++i)
                        for (size_t k = 0; k < 4; ++k) {
                            const float b = bone[i * 4 + k];
                            const bool one = b >= 0 && b < static_cast<float>(kMostBones);
                            follows[i].bone[k] = one ? static_cast<uint16_t>(b) : uint16_t{0};
                            follows[i].weight[k] = one ? weight[i * 4 + k] : 0;
                        }
                }
                if (attributes->get("JOINTS_1")) leftOut("corners that follow more than four bones (the first four)");
            }
            std::vector<Look> looks;
            for (const Json& t : p.items("targets")) {
                making(n, 2 * sizeof(Vec3));
                const std::vector<float> move = read("POSITION", 3, &t), turn = read("NORMAL", 3, &t);
                const auto vectors = [&](const std::vector<float>& of) {
                    std::vector<Vec3> all(of.size() / 3);
                    for (size_t i = 0; i < all.size(); ++i) {
                        all[i] = {of[i * 3], of[i * 3 + 1], of[i * 3 + 2]};
                        if (!finite(all[i])) all[i] = {};
                    }
                    return all;
                };
                Look& l = looks.emplace_back(vectors(move), vectors(turn));
                if (l.move.empty()) {   // (its place in the list stays: the numbers go by it)
                    l.move.resize(n);
                    if (t.get("POSITION")) leftOut("a shape's other look that can't be read");
                }
            }
            auto mesh = Mesh::make(std::move(v), std::move(indices), std::move(follows), std::move(looks));
            if (!mesh) {
                leftOut("a shape whose numbers can't be");
                continue;
            }
            out.push_back({std::move(mesh), material(p.index("material"))});
        }
        return meshes_.emplace(which, std::move(out)).first->second;
    }

    // ── movement ──
    Animation animation(const Json& a) {
        Animation out;
        out.name = std::string{a.text_of("name")};
        const auto samplers = a.items("samplers");
        for (const Json& c : a.items("channels")) {
            const Json* target = c.get("target");
            const auto sampler = c.index("sampler");
            if (!target || !sampler) continue;
            if (*sampler >= samplers.size()) throw Bad{"one of its animations names a sampler it hasn't"};
            const auto node = target->index("node");
            if (!node) continue;
            if (*node >= made_.size()) throw Bad{"one of its animations names a node it hasn't"};
            const std::string_view path = target->text_of("path");
            Animation::Track t;
            t.node = made_[*node];
            if (!t.node) continue;   // (a node of another scene)
            if (path == "translation") t.what = Animation::Track::What::Move;
            else if (path == "rotation") t.what = Animation::Track::What::Turn;
            else if (path == "scale") t.what = Animation::Track::What::Scale;
            else if (path == "weights") t.what = Animation::Track::What::Looks;
            else continue;
            const size_t looks = t.node->looks.size();
            if (t.what == Animation::Track::What::Looks && !looks) {
                leftOut("an animation of looks for a shape that has none");
                continue;
            }
            const Json& s = samplers[*sampler];
            const std::string_view how = s.text_of("interpolation");
            t.how = how == "STEP" ? Animation::Track::How::Step : how == "CUBICSPLINE" ? Animation::Track::How::Curve : Animation::Track::How::Linear;
            size_t n = 0, values = 0;
            t.times = floats(s.index("input"), 1, n);
            const bool by_look = t.what == Animation::Track::What::Looks;   // (a number each, one after another)
            const size_t parts = t.what == Animation::Track::What::Turn ? 4 : by_look ? 1 : 3;
            t.values = floats(s.index("output"), parts, values);
            // Each moment later than the last, and numbers for every one of them.
            bool in_order = n > 0 && values == n * (t.how == Animation::Track::How::Curve ? 3 : 1) * (by_look ? looks : 1);
            for (size_t i = 0; in_order && i < n; ++i) in_order = std::isfinite(t.times[i]) && t.times[i] >= 0 && (!i || t.times[i] > t.times[i - 1]);
            for (size_t i = 0; in_order && i < t.values.size(); ++i) in_order = std::isfinite(t.values[i]);
            if (!in_order) {
                leftOut("an animation whose numbers can't be");
                continue;
            }
            out.length = std::max(out.length, t.times.back());
            out.tracks.push_back(std::move(t));
        }
        return out;
    }

    // ── bones ──
    std::shared_ptr<const Skin> skin(size_t which) {
        const auto all = doc_.items("skins");
        if (which >= all.size()) throw Bad{"it names a skin it hasn't"};
        if (const auto it = skins_.find(which); it != skins_.end()) return it->second;
        auto made = std::make_shared<Skin>();
        const auto bones = all[which].items("joints");
        bool whole = !bones.empty() && bones.size() <= kMostBones;
        for (size_t i = 0; whole && i < bones.size(); ++i) {
            const Node* bone = made_[asIndex(bones[i], made_.size(), "node")];
            whole = bone;   // (or it's in another scene)
            made->bones.push_back(bone);
        }
        if (const auto at = all[which].index("inverseBindMatrices"); whole && at) {
            size_t n = 0;
            const std::vector<float> numbers = floats(at, 16, n);
            whole = n >= bones.size() && std::all_of(numbers.begin(), numbers.end(), [](float v) { return std::isfinite(v); });
            made->unbend.resize(whole ? bones.size() : 0);
            for (size_t i = 0; i < made->unbend.size(); ++i) std::copy_n(numbers.begin() + static_cast<std::ptrdiff_t>(i * 16), 16, made->unbend[i].m.begin());
        }
        if (!whole) {
            leftOut("bones that can't be: their shapes as they are at rest");
            made = nullptr;
        }
        return skins_.emplace(which, std::move(made)).first->second;
    }

    // ── the tree ──
    void build(Node& under, size_t which, int depth) {
        const auto nodes = doc_.items("nodes");
        if (depth > kDeepest) throw Bad{"its nodes are nested too deep"};
        if (used_[which]) throw Bad{"one of its nodes is in two places"};
        used_[which] = true;
        const Json& j = nodes[which];
        Node& n = under.add(std::string{j.text_of("name")});
        made_[which] = &n;
        if (const auto m = j.numbers<16>("matrix")) {
            Mat4 mat;
            std::copy(m->begin(), m->end(), mat.m.begin());
            Vec3 x = mat.column(0), y = mat.column(1), z = mat.column(2);
            n.move = mat.column(3);
            n.scale = {length(x), length(y), length(z)};
            if (determinant3(mat) < 0) n.scale.x = -n.scale.x, x = -x;
            x = normalize(x, {1, 0, 0});
            y = normalize(y - x * dot(x, y), {0, 1, 0});   // (a slant, which nodes haven't, is lost)
            z = cross(x, y);
            // The turn with those axes.
            const float trace = x.x + y.y + z.z;
            Quat q;
            if (trace > 0) {
                const float s = std::sqrt(trace + 1) * 2;
                q = {(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, s / 4};
            } else if (x.x > y.y && x.x > z.z) {
                const float s = std::sqrt(1 + x.x - y.y - z.z) * 2;
                q = {s / 4, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s};
            } else if (y.y > z.z) {
                const float s = std::sqrt(1 + y.y - x.x - z.z) * 2;
                q = {(y.x + x.y) / s, s / 4, (z.y + y.z) / s, (z.x - x.z) / s};
            } else {
                const float s = std::sqrt(1 + z.z - x.x - y.y) * 2;
                q = {(z.x + x.z) / s, (z.y + y.z) / s, s / 4, (x.y - y.x) / s};
            }
            n.turn = normalize(q);
        } else {
            if (const auto t = j.numbers<3>("translation")) n.move = {(*t)[0], (*t)[1], (*t)[2]};
            if (const auto r = j.numbers<4>("rotation")) n.turn = normalize(Quat{(*r)[0], (*r)[1], (*r)[2], (*r)[3]});
            if (const auto s = j.numbers<3>("scale")) n.scale = {(*s)[0], (*s)[1], (*s)[2]};
        }
        if (const auto m = j.index("mesh")) {
            n.parts = parts(*m);
            size_t looks = 0;
            for (const Part& p : n.parts) looks = std::max(looks, p.mesh->looks().size());
            // How much of each at first: the node's own word, or its mesh's.
            n.looks.assign(looks, 0);
            const auto said = j.items("weights").empty() ? doc_.items("meshes")[*m].items("weights") : j.items("weights");
            for (size_t i = 0; i < std::min(looks, said.size()); ++i)
                if (said[i].kind == Json::Kind::Number) n.looks[i] = static_cast<float>(said[i].number);
        }
        if (const auto s = j.index("skin"); s && !n.parts.empty()) skinned_.emplace_back(&n, *s);
        if (const auto c = j.index("camera")) {
            const auto cameras = doc_.items("cameras");
            if (*c >= cameras.size()) throw Bad{"it names a camera it hasn't"};
            Camera cam;
            if (const Json* o = cameras[*c].get("orthographic")) {
                cam.orthographic = true;
                cam.height = 2 * o->number_or("ymag", 1);
                cam.near = o->number_or("znear", cam.near);
                cam.far = o->number_or("zfar", cam.far);
            } else if (const Json* p = cameras[*c].get("perspective")) {
                cam.fov_y = p->number_or("yfov", cam.fov_y);
                cam.near = p->number_or("znear", cam.near);
                cam.far = p->number_or("zfar", 1e6f);
            }
            n.camera = cam;
        }
        // A lamp (KHR_lights_punctual). Its numbers are lux and candela; ours are 1 for a white
        // wall just white, which is pi of theirs.
        if (const Json* e = j.get("extensions"))
            if (const Json* l = e->get("KHR_lights_punctual"))
                if (const auto which = l->index("light")) {
                    const Json* all = doc_.get("extensions");
                    all = all ? all->get("KHR_lights_punctual") : nullptr;
                    const auto lamps = all ? all->items("lights") : std::span<const Json>{};
                    if (*which >= lamps.size()) throw Bad{"it names a light it hasn't"};
                    const Json& lamp = lamps[*which];
                    Light light;
                    const std::string_view kind = lamp.text_of("type");
                    light.kind = kind == "point" ? Light::Kind::Point : kind == "spot" ? Light::Kind::Spot : Light::Kind::Sun;
                    if (const auto c = lamp.numbers<3>("color")) light.color = {(*c)[0], (*c)[1], (*c)[2]};
                    light.power = std::max(lamp.number_or("intensity", 1), 0.0f) / kPi;
                    light.range = std::max(lamp.number_or("range", 0), 0.0f);
                    if (const Json* spot = lamp.get("spot")) {
                        light.inner = spot->number_or("innerConeAngle", 0);
                        light.outer = spot->number_or("outerConeAngle", kPi / 4);
                    } else if (light.kind == Light::Kind::Spot) {
                        light.outer = kPi / 4;
                    }
                    n.light = light;
                }
        for (const Json& c : j.items("children")) build(n, asIndex(c, nodes.size(), "node"), depth + 1);
    }

    const GltfSource& from_;
    Json doc_;
    std::optional<std::string_view> own_;   // a .glb's own numbers
    std::vector<std::unique_ptr<std::string>> kept_;
    std::map<size_t, std::optional<std::string_view>> buffers_;
    std::map<std::pair<size_t, bool>, std::shared_ptr<const Texture>> pictures_;
    std::map<size_t, std::shared_ptr<const Material>> materials_;
    std::map<size_t, std::vector<Part>> meshes_;
    std::map<size_t, std::shared_ptr<const Skin>> skins_;
    std::vector<std::pair<Node*, size_t>> skinned_;   // and the skin each is to have
    std::vector<bool> used_;
    std::vector<Node*> made_;   // by the file's number for each
    std::set<std::string> left_out_;
    size_t made_bytes_ = 0;
    std::vector<uint32_t> own_at_;   // parts(): a corner of the file's table → the shape's own (all none between shapes)
};

}  // namespace

std::expected<Model, std::string> loadGltf(std::string_view bytes, const GltfSource& from) {
    try {
        return Reader(bytes, from).model();
    } catch (const Bad& b) {
        return std::unexpected("This model can't be read: " + b.what + ".");
    } catch (const std::bad_alloc&) {
        return std::unexpected(std::string{"This model can't be read: there's no memory for it."});
    } catch (const std::length_error&) {
        return std::unexpected(std::string{"This model can't be read: there's no memory for it."});
    }
}

}  // namespace fbx::x3d
