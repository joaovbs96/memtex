// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#include "memtex/mips.h"
#include "memtex/texture.h"

#include "memory.h"
#include "sources.h"

#include <tbb/collaborative_call_once.h>
#include <tbb/task_arena.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <exception>
#include <mutex>
#include <random>
#include <shared_mutex>
#include <unordered_map>

#ifdef _WIN32
#include <malloc.h>
#endif

namespace memtex {

// ---------------------------------------------------------------- utilities

size_t PixelTypeSize(PixelType type)
{
    switch (type) {
    case PixelType::UInt8: return 1;
    case PixelType::UInt16: return 2;
    case PixelType::Half: return 2;
    case PixelType::Float: return 4;
    }
    return 0;
}

OIIO::TypeDesc ToTypeDesc(PixelType type)
{
    switch (type) {
    case PixelType::UInt8: return OIIO::TypeDesc::UINT8;
    case PixelType::UInt16: return OIIO::TypeDesc::UINT16;
    case PixelType::Half: return OIIO::TypeDesc::HALF;
    case PixelType::Float: return OIIO::TypeDesc::FLOAT;
    }
    return OIIO::TypeDesc::UNKNOWN;
}

std::optional<PixelType> FromTypeDesc(OIIO::TypeDesc type)
{
    switch (type.basetype) {
    case OIIO::TypeDesc::UINT8: return PixelType::UInt8;
    case OIIO::TypeDesc::UINT16: return PixelType::UInt16;
    case OIIO::TypeDesc::HALF: return PixelType::Half;
    case OIIO::TypeDesc::FLOAT: return PixelType::Float;
    default: return std::nullopt;
    }
}

namespace {
struct Counters {
    std::atomic<uint64_t> copies{0}, bytesCopied{0}, allocations{0}, bytesAllocated{0}, mipBuilds{0},
        levelsBuilt{0};
};
Counters &counters()
{
    static Counters c;
    return c;
}
} // namespace

Stats GetStats()
{
    auto &c = counters();
    return {c.copies.load(), c.bytesCopied.load(), c.allocations.load(),
            c.bytesAllocated.load(), c.mipBuilds.load(), c.levelsBuilt.load()};
}

void ResetStats()
{
    auto &c = counters();
    c.copies = c.bytesCopied = c.allocations = c.bytesAllocated = c.mipBuilds = c.levelsBuilt = 0;
}

void CountCopy(size_t bytes)
{
    counters().copies++;
    counters().bytesCopied += bytes;
}

void CountAllocation(size_t bytes)
{
    counters().allocations++;
    counters().bytesAllocated += bytes;
}

namespace detail {
std::shared_ptr<std::byte> AllocateAligned(size_t bytes)
{
    constexpr size_t kAlign = 4096;
    const size_t total = bytes + kTailPadding;
#ifdef _WIN32
    void *p = _aligned_malloc(total, kAlign);
    if (!p) throw std::bad_alloc();
    std::memset(static_cast<std::byte *>(p) + bytes, 0, kTailPadding);
    CountAllocation(bytes);
    return std::shared_ptr<std::byte>(static_cast<std::byte *>(p), [](std::byte *q) { _aligned_free(q); });
#else
    void *p = std::aligned_alloc(kAlign, (total + kAlign - 1) / kAlign * kAlign);
    if (!p) throw std::bad_alloc();
    std::memset(static_cast<std::byte *>(p) + bytes, 0, kTailPadding);
    CountAllocation(bytes);
    return std::shared_ptr<std::byte>(static_cast<std::byte *>(p), [](std::byte *q) { std::free(q); });
#endif
}
} // namespace detail

PixelBuffer AllocatePixels(int width, int height, int channels, PixelType type)
{
    PixelBuffer buffer;
    buffer.rowStride = static_cast<int64_t>(width) * channels * PixelTypeSize(type);
    buffer.bytes = static_cast<size_t>(buffer.rowStride) * height;
    buffer.tailPadding = detail::kTailPadding;
    buffer.memory = detail::AllocateAligned(buffer.bytes);
    return buffer;
}

std::optional<ParsedUri> ParseUri(std::string_view uri)
{
    constexpr std::string_view kPrefix = "memtex:/";
    if (uri.size() < kPrefix.size()) return std::nullopt;
    for (size_t i = 0; i < kPrefix.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(uri[i])) != kPrefix[i]) return std::nullopt;
    std::string_view rest = uri.substr(kPrefix.size());
    ParsedUri parsed;
    if (auto q = rest.find('?'); q != std::string_view::npos) {
        std::string_view query = rest.substr(q + 1);
        rest = rest.substr(0, q);
        if (query.size() < 3 || query.substr(0, 2) != "v=") return std::nullopt;
        query.remove_prefix(2);
        auto [end, ec] = std::from_chars(query.data(), query.data() + query.size(), parsed.version);
        if (ec != std::errc() || end != query.data() + query.size() || parsed.version == 0) return std::nullopt;
    }
    if (rest.empty() || rest.front() == '/') return std::nullopt;
    parsed.name = std::string(rest);
    return parsed;
}

std::optional<ParsedUri> ParseUriInPath(std::string_view path)
{
    constexpr std::string_view kScheme = "memtex:";
    for (size_t i = 0; i + kScheme.size() <= path.size(); ++i) {
        if (i != 0 && path[i - 1] != '/' && path[i - 1] != '\\') continue;
        bool match = true;
        for (size_t k = 0; k < kScheme.size() && match; ++k)
            match = std::tolower(static_cast<unsigned char>(path[i + k])) == kScheme[k];
        if (!match) continue;
        std::string tail(path.substr(i));
        std::replace(tail.begin(), tail.end(), '\\', '/');
        if (auto parsed = ParseUri(tail)) return parsed;
    }
    return std::nullopt;
}

std::string MakeUri(std::string_view name, uint64_t version)
{
    std::string uri = "memtex:/" + std::string(name);
    if (version) uri += "?v=" + std::to_string(version);
    return uri;
}

std::string ReaderExtension(Texture const &texture)
{
    if (texture.encoded().empty()) return "memtex";
    return texture.source().encodedExtension();
}

// ---------------------------------------------------------------- Texture

struct Texture::Impl {
    tbb::collaborative_once_flag once;
    std::atomic<bool> ready{false};
    MipChain chain;
    std::vector<std::shared_ptr<std::byte>> read; // provided levels read into owned memory
    const std::byte *readTop = nullptr;            // level 0 among them
    std::string error;
};

namespace {
tbb::task_arena &BuildArena()
{
    static tbb::task_arena arena;
    return arena;
}

MipChainOptions ChainOptions(MipOptions const &mips)
{
    MipChainOptions o;
    o.filter = mips.filter.empty() ? "box" : mips.filter;
    o.convertFrom = mips.convertFrom;
    o.convertTo = mips.convertTo;
    o.levelType = mips.levelType;
    o.regenerate = mips.mode == MipMode::Regenerate;
    return o;
}
} // namespace

Texture::Texture() = default;

Texture::~Texture()
{
    // The library's memory goes first, then the host's, then the callback.
    m_impl.reset();
    m_source.reset();
    m_desc.source = RawImage{};
    m_desc.keepAlive.reset();
    if (m_desc.onRelease) m_desc.onRelease();
}

std::string Texture::uri() const { return MakeUri(m_name, m_version); }

int Texture::levelCount() const
{
    if (m_mips.mode == MipMode::Off) return m_info.providedLevels;
    return MipLevelCount(m_info.width, m_info.height);
}

PixelType Texture::levelType() const
{
    if (m_mips.mode == MipMode::Off) return m_info.type;
    return m_mips.levelType.value_or(m_info.type);
}

namespace {

bool ConvertsColor(MipOptions const &mips)
{
    return mips.mode != MipMode::Off && !mips.convertFrom.empty() && !mips.convertTo.empty() &&
           mips.convertFrom != mips.convertTo;
}

} // namespace

bool Texture::convertsTopLevel() const
{
    if (m_mips.mode == MipMode::Off) return false;
    return ConvertsColor(m_mips) || levelType() != m_info.type;
}

std::string const &Texture::levelColorSpace() const
{
    return ConvertsColor(m_mips) ? m_mips.convertTo : m_desc.colorSpace;
}

bool Texture::levelsReady() const { return m_impl->ready.load(std::memory_order_acquire); }

std::string const &Texture::buildError() const
{
    static const std::string none;
    return levelsReady() ? m_impl->error : none;
}

std::span<const std::byte> Texture::encoded() const { return m_source->encoded(); }

std::optional<LevelView> Texture::topLevel() const
{
    if (auto v = m_source->view(0)) return v;
    if (!levelsReady()) return std::nullopt;
    if (m_impl->readTop) {
        // Level 0 was read into owned memory in the source type.
        const int64_t stride = static_cast<int64_t>(m_info.width) * static_cast<int64_t>(pixelBytes());
        return LevelView{m_impl->readTop, m_info.width, m_info.height, stride, detail::kTailPadding};
    }
    return std::nullopt;
}

std::span<const LevelView> Texture::levels() const
{
    tbb::collaborative_call_once(m_impl->once, [this] {
        Impl &impl = *m_impl;
        // Exceptions (allocation, a host ImageSource, OpenImageIO) end the build
        // as a failure: levels() returns empty, and a prefetch task never throws.
        try {
            MipChainInput input;
            input.channels = m_info.channels;
            input.type = m_info.type;
            const int wanted = m_mips.mode == MipMode::Regenerate ? 1 : m_info.providedLevels;
            for (int level = 0; level < wanted; ++level) {
                if (auto v = m_source->view(level)) {
                    input.levels.push_back(*v);
                    continue;
                }
                // Not in memory in the source type: read it once into owned memory.
                int w = 0, h = 0;
                MipLevelSize(m_info.width, m_info.height, level, w, h);
                const int64_t stride = static_cast<int64_t>(w) * static_cast<int64_t>(pixelBytes());
                auto memory = detail::AllocateAligned(static_cast<size_t>(stride) * h);
                if (!m_source->read(level, m_info.type, memory.get(), stride, &impl.error)) break;
                CountCopy(static_cast<size_t>(stride) * h);
                input.levels.push_back({memory.get(), w, h, stride, detail::kTailPadding});
                if (level == 0) impl.readTop = memory.get();
                impl.read.push_back(std::move(memory));
            }
            if (static_cast<int>(input.levels.size()) < wanted) {
                if (impl.error.empty()) impl.error = "the source did not provide its levels";
            } else if (m_mips.mode == MipMode::Off) {
                impl.chain.type = m_info.type;
                impl.chain.levels = input.levels;
            } else {
                if (!BuildMipChain(input, ChainOptions(m_mips), impl.chain, &impl.error)) impl.chain = {};
                counters().mipBuilds++;
                counters().levelsBuilt += impl.chain.storage.size();
            }
        } catch (std::exception const &e) {
            impl.chain = {};
            impl.error = std::string("level build failed: ") + e.what();
        } catch (...) {
            impl.chain = {};
            impl.error = "level build failed";
        }
        if (impl.chain.levels.empty() && impl.error.empty()) impl.error = "no levels";
        impl.ready.store(true, std::memory_order_release);
    });
    return m_impl->chain.levels;
}

void Texture::prefetch() const
{
    if (levelsReady()) return;
    TexturePtr self = shared_from_this();
    BuildArena().enqueue([self] { self->levels(); });
}

// ---------------------------------------------------------------- Registry

struct StringHash {
    using is_transparent = void;
    size_t operator()(std::string_view s) const { return std::hash<std::string_view>{}(s); }
};

struct Registry::Impl {
    struct Slot {
        TexturePtr current;
        // Superseded or removed versions, by version, so a lookup locks only
        // the match: a version locked under the mutex could otherwise be
        // released (and run onRelease) while the mutex is held.
        std::vector<std::pair<uint64_t, std::weak_ptr<const Texture>>> older;
    };
    const uint64_t id = []() -> uint64_t {
        std::random_device device;
        uint64_t value = (static_cast<uint64_t>(device()) << 32) ^ device();
        value ^= static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        // splitmix64 finaliser, so close inputs give unrelated ids
        value += 0x9e3779b97f4a7c15ull;
        value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
        value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
        value ^= value >> 31;
        return value ? value : 1;
    }();
    mutable std::shared_mutex mutex;
    std::unordered_map<std::string, Slot, StringHash, std::equal_to<>> slots;
    // Names removed while an older version may still be held: their slots stay
    // (without a current version) so "?v=" URIs keep resolving, and are erased
    // once no version is alive.
    std::vector<std::string> removed;

    // Called with the mutex held exclusively.
    void sweepRemoved()
    {
        std::erase_if(removed, [this](std::string const &name) {
            auto it = slots.find(name);
            if (it == slots.end()) return true;
            if (it->second.current) return true; // published again
            std::erase_if(it->second.older, [](auto const &w) { return w.second.expired(); });
            if (!it->second.older.empty()) return false;
            slots.erase(it);
            return true;
        });
    }
    MipOptions defaults{MipMode::FillMissing, "box", {}, {}, std::nullopt, BuildTiming::Lazy};

    std::mutex listenerMutex;
    std::vector<std::pair<int, Listener>> listeners;
    int nextListener = 1;

    void notify(std::string const &name, uint64_t version)
    {
        std::vector<Listener> copy;
        {
            std::lock_guard lock(listenerMutex);
            for (auto const &[id, l] : listeners) copy.push_back(l);
        }
        // A throwing listener must not undo or abort the change that
        // triggered it: report it and go on with the others.
        for (auto const &l : copy) {
            try {
                l(name, version);
            } catch (std::exception const &e) {
                std::fprintf(stderr, "memtex: listener for '%s' threw: %s\n", name.c_str(), e.what());
            } catch (...) {
                std::fprintf(stderr, "memtex: listener for '%s' threw an unknown exception\n", name.c_str());
            }
        }
    }
};

Registry::Registry() : m_impl(std::make_unique<Impl>()) {}
Registry::~Registry() = default;

Registry &Registry::global()
{
    // Leaked on purpose: versions may be released by consumers during static
    // destruction in other modules.
    static Registry *registry = new Registry();
    return *registry;
}

uint64_t Registry::id() const { return m_impl->id; }

void Registry::setDefaultMipOptions(MipOptions const &options)
{
    std::unique_lock lock(m_impl->mutex);
    MipOptions o = options;
    if (o.mode == MipMode::Inherit) o.mode = m_impl->defaults.mode;
    if (o.filter.empty()) o.filter = m_impl->defaults.filter;
    if (o.timing == BuildTiming::Inherit) o.timing = m_impl->defaults.timing;
    m_impl->defaults = o;
}

MipOptions Registry::defaultMipOptions() const
{
    std::shared_lock lock(m_impl->mutex);
    return m_impl->defaults;
}

namespace {
uint64_t Fail(std::string *error, std::string message)
{
    if (error) *error = std::move(message);
    return 0;
}

bool ValidName(std::string_view name)
{
    // The name goes into URIs: no query, fragment, backslash or control
    // characters, and no leading slash (that belongs to the URI form).
    if (name.empty() || name.front() == '/') return false;
    for (unsigned char c : name)
        if (c < 0x20 || c == '?' || c == '#' || c == '\\') return false;
    return true;
}
} // namespace

uint64_t Registry::publish(std::string_view name, TextureDesc desc, std::string *error)
{
    if (!ValidName(name))
        return Fail(error, "invalid name \"" + std::string(name) +
                               "\": it must be non-empty, not start with '/' and have no '?', '#', '\\' or "
                               "control characters");
    SourceKind kind = SourceKind::Raw;
    std::shared_ptr<const ImageSource> source = detail::MakeSource(desc, name, kind, error);
    if (!source) return 0;
    ImageInfo info;
    if (!source->describe(info, error)) return 0;
    if (info.width <= 0 || info.height <= 0 || info.channels < 1 || info.channels > 4 || info.providedLevels < 1)
        return Fail(error, "the source described an empty image or more than 4 channels");

    MipOptions resolved = defaultMipOptions();
    MipOptions const &asked = desc.mips;
    if (asked.mode != MipMode::Inherit) resolved.mode = asked.mode;
    if (!asked.filter.empty()) resolved.filter = asked.filter;
    if (!asked.convertFrom.empty()) resolved.convertFrom = asked.convertFrom;
    if (!asked.convertTo.empty()) resolved.convertTo = asked.convertTo;
    if (asked.levelType) resolved.levelType = asked.levelType;
    if (asked.timing != BuildTiming::Inherit) resolved.timing = asked.timing;
    if (!IsKnownFilter(resolved.filter)) return Fail(error, "unknown mip filter \"" + resolved.filter + "\"");
    if (resolved.convertFrom.empty() != resolved.convertTo.empty())
        return Fail(error, "a colour conversion needs both convertFrom and convertTo");

    std::unique_ptr<Texture> texture(new Texture());
    texture->m_name = std::string(name);
    texture->m_kind = kind;
    texture->m_info = info;
    texture->m_impl = std::make_unique<Texture::Impl>();
    texture->m_mips = resolved;
    texture->m_desc = std::move(desc);
    texture->m_source = std::move(source);

    // Process-wide, so versions also tell textures of different registries
    // apart (cache names, URIs).
    static std::atomic<uint64_t> nextVersion{1};
    const uint64_t version = nextVersion.fetch_add(1);
    texture->m_version = version;
    TexturePtr shared(texture.release());
    TexturePtr previous; // released outside the lock
    {
        std::unique_lock lock(m_impl->mutex);
        m_impl->sweepRemoved();
        auto &slot = m_impl->slots[std::string(name)];
        std::erase_if(slot.older, [](auto const &w) { return w.second.expired(); });
        if (slot.current) slot.older.emplace_back(slot.current->version(), slot.current);
        previous = std::move(slot.current);
        slot.current = shared;
    }
    previous.reset();
    if (resolved.timing == BuildTiming::Eager) shared->prefetch();
    m_impl->notify(shared->name(), version);
    return version;
}

bool Registry::remove(std::string_view name)
{
    TexturePtr dropped; // released outside the lock
    {
        std::unique_lock lock(m_impl->mutex);
        auto it = m_impl->slots.find(name);
        if (it == m_impl->slots.end() || !it->second.current) return false;
        // The registry stops holding the version; readers that still hold it
        // keep it resolvable through "?v=".
        it->second.older.emplace_back(it->second.current->version(), it->second.current);
        dropped = std::move(it->second.current);
        m_impl->removed.emplace_back(name);
        m_impl->sweepRemoved();
    }
    m_impl->notify(std::string(name), 0);
    return true;
}

TexturePtr Registry::find(std::string_view name) const
{
    std::shared_lock lock(m_impl->mutex);
    auto it = m_impl->slots.find(name);
    return it == m_impl->slots.end() ? nullptr : it->second.current;
}

TexturePtr Registry::find(std::string_view name, uint64_t version) const
{
    std::shared_lock lock(m_impl->mutex);
    auto it = m_impl->slots.find(name);
    if (it == m_impl->slots.end()) return nullptr;
    if (it->second.current && it->second.current->version() == version) return it->second.current;
    for (auto const &[v, w] : it->second.older)
        if (v == version) return w.lock();
    return nullptr;
}

std::vector<TexturePtr> Registry::list() const
{
    std::shared_lock lock(m_impl->mutex);
    std::vector<TexturePtr> out;
    out.reserve(m_impl->slots.size());
    for (auto const &[name, slot] : m_impl->slots)
        if (slot.current) out.push_back(slot.current);
    return out;
}

int Registry::addListener(Listener listener)
{
    std::lock_guard lock(m_impl->listenerMutex);
    const int id = m_impl->nextListener++;
    m_impl->listeners.emplace_back(id, std::move(listener));
    return id;
}

void Registry::removeListener(int id)
{
    std::lock_guard lock(m_impl->listenerMutex);
    std::erase_if(m_impl->listeners, [id](auto const &p) { return p.first == id; });
}

} // namespace memtex
