// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once
// Host-facing API: describe an image that lives in memory, publish it under a
// name, and look up immutable versions of it.

#include "memtex/api.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <OpenImageIO/imagebuf.h>

namespace memtex {

enum class PixelType : uint8_t { UInt8, UInt16, Half, Float };
MEMTEX_API size_t PixelTypeSize(PixelType type);
MEMTEX_API OIIO::TypeDesc ToTypeDesc(PixelType type);
MEMTEX_API std::optional<PixelType> FromTypeDesc(OIIO::TypeDesc type);

enum class AlphaMode : uint8_t { None, Straight, Premultiplied };

// One image level in memory. Channels are interleaved; a row's pixels are
// contiguous, rows are rowStride bytes apart (rowStride >= width * pixel bytes).
struct LevelView {
    const std::byte *data = nullptr;
    int width = 0;
    int height = 0;
    int64_t rowStride = 0;
    // Bytes that may be read past the last pixel of the last row (vector loads
    // in consumers read a little beyond the last texel).
    size_t tailPadding = 0;

    size_t spanBytes(size_t pixelBytes) const
    {
        return height ? static_cast<size_t>(rowStride) * (height - 1) + width * pixelBytes : 0;
    }
};

// What a source provides, read once when a texture is published.
struct ImageInfo {
    int width = 0, height = 0, channels = 0;
    PixelType type = PixelType::UInt8;
    int providedLevels = 0; // levels present in the source (>= 1)
};

// Input kind (a): raw pixels, optionally with the host's own mip levels.
struct RawImage {
    int width = 0;
    int height = 0;
    int channels = 0; // 1-4
    PixelType type = PixelType::UInt8;
    const void *pixels = nullptr;
    int64_t rowStride = 0; // 0: tightly packed
    size_t tailPadding = 0;
    // Levels 1..n, each max(1, floor(previous / 2)) in each axis, same pixel
    // type and channels as level 0. A level's rowStride of 0 means tight.
    std::vector<LevelView> mips;
};

// Input kind (b): the bytes of an encoded image file, typically a tiled
// OpenImageIO texture (TIFF or OpenEXR .tx), with or without mip levels.
struct EncodedImage {
    const void *bytes = nullptr;
    size_t size = 0;
    // OpenImageIO format name or extension ("tiff", "openexr", "tx", "png").
    // Empty: taken from the texture name's extension.
    std::string format;
};

// Input kind (c): OpenImageIO image buffers, level 0 first. Buffers with local
// pixels of the level-0 pixel type are used in place; others (backed by a
// file or an ImageCache, or of another pixel type) are read once into owned
// memory.
struct ImageBufImage {
    std::vector<std::shared_ptr<const OIIO::ImageBuf>> levels;
};

// Extension point for other input kinds. A source describes itself once, then
// serves each provided level either in place (view) or by reading it into
// memory the library owns (read). Implementations must be thread-safe for
// concurrent const calls; the texture keeps the source alive with its version.
class MEMTEX_API ImageSource {
public:
    virtual ~ImageSource();
    // Size, channels (1-4), pixel type and number of provided levels. Called
    // once, on the publishing thread. Level n is max(1, floor(level0 / 2^n)).
    virtual bool describe(ImageInfo &info, std::string *error) const = 0;
    // Provided level `level` as it sits in memory, in the described pixel
    // type, or nullopt when it has to be read (no copy happens through here).
    virtual std::optional<LevelView> view(int level) const;
    // Writes provided level `level` as `type` into dst, rows rowStride bytes
    // apart. Called only when view() returned nullopt.
    virtual bool read(int level, PixelType type, std::byte *dst, int64_t rowStride, std::string *error) const;
    // The encoded file bytes, when the source is an encoded image that readers
    // with their own decoders (OpenImageIO, Hio) can take as they are.
    virtual std::span<const std::byte> encoded() const;
    // Extension of the encoded format ("tx", "png", "exr"); empty otherwise.
    virtual std::string encodedExtension() const;
};

enum class MipMode : uint8_t {
    Inherit,     // use the registry default
    Off,         // only the levels the source provides
    FillMissing, // generate the levels below the last provided one
    Regenerate,  // keep level 0, generate every level below it
};

enum class BuildTiming : uint8_t { Inherit, Lazy, Eager };

struct MipOptions {
    MipMode mode = MipMode::Inherit;
    // "" inherits. "box" matches make_texture's default chain bit for bit;
    // any OpenImageIO Filter2D name (lanczos3, blackman-harris, mitchell,
    // gaussian, catmull-rom, triangle, ...) matches maketx --filter.
    std::string filter;
    // maketx --colorconvert: convert level 0 before the chain is built (this
    // turns level 0 into a converted copy). Empty: no conversion.
    std::string convertFrom, convertTo;
    // Storage type of the generated levels (maketx -d). Empty: the source type.
    std::optional<PixelType> levelType;
    BuildTiming timing = BuildTiming::Inherit;
};

struct TextureDesc {
    std::variant<RawImage, EncodedImage, ImageBufImage, std::shared_ptr<const ImageSource>> source;
    std::string colorSpace; // e.g. "srgb_texture", "lin_rec709", "raw"; empty: unknown
    AlphaMode alpha = AlphaMode::None;
    MipOptions mips;
    // Shared ownership of the host memory, released with the last version
    // reader. Optional: without it the host must keep the memory alive until
    // onRelease runs.
    std::shared_ptr<const void> keepAlive;
    // Runs once, on any thread, when no reader of this version remains.
    std::function<void()> onRelease;
};

enum class SourceKind : uint8_t { Raw, Encoded, ImageBuf, Custom };

// Number of levels of a full chain down to 1x1, and the size of one level.
MEMTEX_API int MipLevelCount(int width, int height);
MEMTEX_API void MipLevelSize(int width, int height, int level, int &levelWidth, int &levelHeight);

// True for "box" and every OpenImageIO Filter2D name.
MEMTEX_API bool IsKnownFilter(std::string_view name);

class Registry;

// One immutable published version.
class MEMTEX_API Texture : public std::enable_shared_from_this<Texture> {
public:
    ~Texture();
    Texture(Texture const &) = delete;
    Texture &operator=(Texture const &) = delete;

    std::string const &name() const { return m_name; }
    uint64_t version() const { return m_version; }
    // "memtex:/<name>?v=<version>": the URI of exactly this version.
    std::string uri() const;
    SourceKind kind() const { return m_kind; }
    TextureDesc const &desc() const { return m_desc; }
    ImageSource const &source() const { return *m_source; }
    ImageInfo const &info() const { return m_info; }
    MipOptions const &mipOptions() const { return m_mips; } // resolved, no Inherit
    size_t pixelBytes() const { return PixelTypeSize(m_info.type) * m_info.channels; }
    // Pixel type of every level levels() returns (the source type unless the
    // mip options convert).
    PixelType levelType() const;
    size_t levelPixelBytes() const { return PixelTypeSize(levelType()) * m_info.channels; }
    // True when levels()[0] is a converted copy of level 0 (colour conversion
    // or a level type other than the source type).
    bool convertsTopLevel() const;
    // Colour space of the levels levels() returns: the mip options' convertTo
    // when they convert colour, else desc().colorSpace.
    std::string const &levelColorSpace() const;

    // Number of levels levels() returns, known without building them.
    int levelCount() const;
    // True when levels() would not build anything.
    bool levelsReady() const;
    // The full resolved chain. Builds what the mip options ask for once per
    // version; concurrent first callers join the same build (no duplicate
    // work). Empty when the build failed (see buildError()).
    std::span<const LevelView> levels() const;
    // Why levels() is empty; valid once levelsReady().
    std::string const &buildError() const;
    // Starts the build on the registry's task arena and returns at once.
    void prefetch() const;
    // Encoded bytes (encoded sources), else empty.
    std::span<const std::byte> encoded() const;
    // Level 0 in the source pixel type without building anything: in place
    // when the source has it in memory, else from a finished build.
    std::optional<LevelView> topLevel() const;

    struct Impl;

private:
    friend class Registry;
    Texture();

    std::string m_name;
    uint64_t m_version = 0;
    SourceKind m_kind = SourceKind::Raw;
    TextureDesc m_desc;
    std::shared_ptr<const ImageSource> m_source;
    ImageInfo m_info;
    MipOptions m_mips;
    std::unique_ptr<Impl> m_impl;
};

using TexturePtr = std::shared_ptr<const Texture>;

// Thread-safe name -> current version map. Lookups take a shared lock and do
// one hash lookup; publishing swaps the current version.
class MEMTEX_API Registry {
public:
    Registry();
    ~Registry();
    // The process-wide registry the Ar resolver reads by default.
    static Registry &global();

    // Publishes a new version. Returns 0 (and sets *error) for an invalid
    // descriptor. Versions are unique within the registry and increase.
    uint64_t publish(std::string_view name, TextureDesc desc, std::string *error = nullptr);
    bool remove(std::string_view name);
    TexturePtr find(std::string_view name) const;
    // A specific version, while some reader still holds it (the registry
    // holds the current version).
    TexturePtr find(std::string_view name, uint64_t version) const;
    // The current version of every published name.
    std::vector<TexturePtr> list() const;

    // Random, non-zero, unique to this registry in this process and across
    // processes (with overwhelming probability). Two copies of the library
    // loaded into one process have different global registries, and a texture
    // published in one is not found in the other: compare the ids to tell.
    uint64_t id() const;

    void setDefaultMipOptions(MipOptions const &options);
    MipOptions defaultMipOptions() const;

    // Called after every publish/remove (name, new version or 0), on the
    // publishing thread, outside the registry lock. Publishes of one name
    // from several threads may notify out of order: call find() for the
    // current version. No registry lock is held, so a listener may call back
    // into the registry (publish, remove, find, addListener, removeListener).
    // An exception thrown by a listener is caught and reported on stderr; the
    // change stands and the other listeners are still called.
    using Listener = std::function<void(std::string const &, uint64_t)>;
    int addListener(Listener listener);
    void removeListener(int id);

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

// Page-aligned pixel memory with tail padding, for hosts that want every
// consumer fast path (no edge copies, aligned uploads).
struct PixelBuffer {
    std::shared_ptr<std::byte> memory;
    int64_t rowStride = 0;
    size_t tailPadding = 0;
    size_t bytes = 0;
    std::byte *data() const { return memory.get(); }
};
MEMTEX_API PixelBuffer AllocatePixels(int width, int height, int channels, PixelType type);

// Process-wide counters of the copies and allocations this library makes.
struct Stats {
    uint64_t copies = 0;      // memcpy/convert/decode passes over pixel data
    uint64_t bytesCopied = 0;
    uint64_t allocations = 0; // pixel allocations
    uint64_t bytesAllocated = 0;
    uint64_t mipBuilds = 0;   // chains built
    uint64_t levelsBuilt = 0;
};
MEMTEX_API Stats GetStats();
MEMTEX_API void ResetStats();
MEMTEX_API void CountCopy(size_t bytes);
MEMTEX_API void CountAllocation(size_t bytes);

// URIs: "memtex:/name" (current version), "memtex:/name?v=7" (pinned).
struct ParsedUri {
    std::string name;
    uint64_t version = 0; // 0: current
};
MEMTEX_API std::optional<ParsedUri> ParseUri(std::string_view uri);
// Like ParseUri, for a path that may have something in front of the URI: a
// "memtex:" name is already complete, so any prefix before it (a MaterialX
// fileprefix, a search path joined to the name, a directory) is ignored. The
// URI starts at the first "memtex:" at the start of the path or right after a
// '/' or '\\'; backslashes after it read as '/'.
MEMTEX_API std::optional<ParsedUri> ParseUriInPath(std::string_view path);
MEMTEX_API std::string MakeUri(std::string_view name, uint64_t version = 0);
// Extension consumers should select a reader by: "memtex" for pixels in
// memory, the encoded format's extension otherwise.
MEMTEX_API std::string ReaderExtension(Texture const &texture);

} // namespace memtex
