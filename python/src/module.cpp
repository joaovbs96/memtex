// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Python bindings of the memtex registry (nanobind).
//
// Arrays are published without copying: the version keeps a reference to the
// Python array (through the buffer protocol or DLPack export nanobind holds)
// and drops it when the last reader of the version goes away. That can happen
// on any thread, with or without the GIL; see ReleaseQueue.
//
// Only plain Python types cross the module boundary (str, int, buffers), so
// the module coexists with other binding systems in one process.

// Python.h (through nanobind) comes before any standard header.
#include <nanobind/nanobind.h>

#include "memtex/texture.h"

#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/string_view.h>
#include <nanobind/stl/vector.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace nb = nanobind;
using namespace memtex;

namespace {

// ------------------------------------------------------------ releasing

// Python references held by published versions. A version is dropped on
// whatever thread releases its last reference: a renderer thread, a TBB
// worker, the publishing thread with the GIL held. Waiting for the GIL there
// could deadlock (the GIL holder may wait for that thread), so a release
// without the GIL is queued and drained by the interpreter (Py_AddPendingCall)
// or by the next call into this module. After the interpreter starts
// shutting down, late releases are leaked: the memory goes with the process.
struct PyHold {
    std::vector<nb::ndarray<nb::ro, nb::device::cpu>> arrays; // hold their exports
    nb::object owner;
};

class ReleaseQueue {
public:
    static ReleaseQueue &get()
    {
        static ReleaseQueue *queue = new ReleaseQueue(); // leaked: used by late releases
        return *queue;
    }

    void release(PyHold *hold)
    {
        if (m_finalizing.load()) return; // leaked on purpose
        if (Py_IsInitialized() && PyGILState_Check()) {
            delete hold;
            return;
        }
        {
            std::lock_guard lock(m_mutex);
            m_pending.push_back(hold);
        }
        bool expected = false;
        if (m_scheduled.compare_exchange_strong(expected, true)) {
            if (Py_AddPendingCall(&ReleaseQueue::pendingCall, nullptr) != 0) m_scheduled = false;
        }
    }

    // With the GIL held.
    void drain()
    {
        std::vector<PyHold *> pending;
        {
            std::lock_guard lock(m_mutex);
            pending.swap(m_pending);
        }
        for (PyHold *hold : pending) delete hold;
    }

    size_t pendingCount()
    {
        std::lock_guard lock(m_mutex);
        return m_pending.size();
    }

    void finalize()
    {
        drain();
        m_finalizing = true;
    }

private:
    static int pendingCall(void *)
    {
        get().m_scheduled = false;
        get().drain();
        return 0;
    }

    std::mutex m_mutex;
    std::vector<PyHold *> m_pending;
    std::atomic<bool> m_scheduled{false};
    std::atomic<bool> m_finalizing{false};
};

std::shared_ptr<const void> Hold(PyHold value)
{
    auto *hold = new PyHold(std::move(value));
    return std::shared_ptr<const void>(hold, [](const void *p) {
        ReleaseQueue::get().release(static_cast<PyHold *>(const_cast<void *>(p)));
    });
}

// Every entry point drains releases queued by other threads.
void Drain() { ReleaseQueue::get().drain(); }

// ------------------------------------------------------------ dtypes

using Array = nb::ndarray<nb::ro, nb::device::cpu>;

std::optional<PixelType> PixelTypeOf(nb::dlpack::dtype dt)
{
    if (dt.lanes != 1) return std::nullopt;
    if (dt == nb::dtype<uint8_t>()) return PixelType::UInt8;
    if (dt == nb::dtype<uint16_t>()) return PixelType::UInt16;
    if (dt == nb::dtype<float>()) return PixelType::Float;
    if (dt.code == uint8_t(nb::dlpack::dtype_code::Float) && dt.bits == 16) return PixelType::Half;
    return std::nullopt;
}

nb::dlpack::dtype DlpackType(PixelType type)
{
    switch (type) {
    case PixelType::UInt8: return nb::dtype<uint8_t>();
    case PixelType::UInt16: return nb::dtype<uint16_t>();
    case PixelType::Half: return {uint8_t(nb::dlpack::dtype_code::Float), 16, 1};
    case PixelType::Float: return nb::dtype<float>();
    }
    return nb::dtype<uint8_t>();
}

char const *TypeName(PixelType type)
{
    switch (type) {
    case PixelType::UInt8: return "uint8";
    case PixelType::UInt16: return "uint16";
    case PixelType::Half: return "float16";
    case PixelType::Float: return "float32";
    }
    return "uint8";
}

PixelType ParseType(std::string const &name)
{
    if (name == "uint8") return PixelType::UInt8;
    if (name == "uint16") return PixelType::UInt16;
    if (name == "float16" || name == "half") return PixelType::Half;
    if (name == "float32" || name == "float") return PixelType::Float;
    throw nb::value_error(("unsupported dtype \"" + name + "\": use uint8, uint16, float16 or float32").c_str());
}

// ------------------------------------------------------------ options

MipMode ParseMipMode(std::optional<std::string> const &mode)
{
    if (!mode) return MipMode::Inherit;
    if (*mode == "off") return MipMode::Off;
    if (*mode == "fill_missing") return MipMode::FillMissing;
    if (*mode == "regenerate") return MipMode::Regenerate;
    throw nb::value_error(("unknown mip mode \"" + *mode + "\": use off, fill_missing or regenerate").c_str());
}

AlphaMode ParseAlpha(std::string const &alpha)
{
    if (alpha == "none") return AlphaMode::None;
    if (alpha == "straight") return AlphaMode::Straight;
    if (alpha == "premultiplied") return AlphaMode::Premultiplied;
    throw nb::value_error(("unknown alpha mode \"" + alpha + "\": use none, straight or premultiplied").c_str());
}

struct Options {
    std::string colorSpace;
    std::string alpha = "none";
    std::optional<std::string> mipMode;
    std::optional<std::string> mipFilter;
    bool eager = false;
};

void Apply(Options const &o, TextureDesc &desc)
{
    desc.colorSpace = o.colorSpace;
    desc.alpha = ParseAlpha(o.alpha);
    desc.mips.mode = ParseMipMode(o.mipMode);
    if (o.mipFilter) desc.mips.filter = *o.mipFilter;
    if (o.eager) desc.mips.timing = BuildTiming::Eager;
}

// ------------------------------------------------------------ arrays

// One image level of an array: (height, width) or (height, width, channels),
// channels contiguous within a pixel, pixels contiguous within a row.
struct Level {
    int width = 0, height = 0, channels = 0;
    PixelType type = PixelType::UInt8;
    const std::byte *data = nullptr;
    int64_t rowStride = 0; // bytes
    bool inPlace = false;  // usable without a copy
};

Level Inspect(Array const &a, char const *what)
{
    if (a.ndim() != 2 && a.ndim() != 3)
        throw nb::value_error((std::string(what) + ": expected an array of shape (height, width) or "
                                                   "(height, width, channels)")
                                  .c_str());
    auto type = PixelTypeOf(a.dtype());
    if (!type) throw nb::type_error((std::string(what) + ": dtype must be uint8, uint16, float16 or float32").c_str());
    Level l;
    l.type = *type;
    l.height = static_cast<int>(a.shape(0));
    l.width = static_cast<int>(a.shape(1));
    l.channels = a.ndim() == 3 ? static_cast<int>(a.shape(2)) : 1;
    if (l.width <= 0 || l.height <= 0) throw nb::value_error((std::string(what) + ": empty image").c_str());
    if (l.channels < 1 || l.channels > 4)
        throw nb::value_error((std::string(what) + ": 1 to 4 channels are supported").c_str());
    l.data = reinterpret_cast<const std::byte *>(a.data());
    const int64_t elem = static_cast<int64_t>(PixelTypeSize(l.type));
    const int64_t sc = a.ndim() == 3 ? a.stride(2) : 1;
    const int64_t sx = a.stride(1), sy = a.stride(0);
    // Channel and pixel strides only matter when there is more than one.
    const bool channelsOk = l.channels == 1 || sc == 1;
    const bool pixelsOk = l.width == 1 || sx == l.channels;
    const bool rowsOk = l.height == 1 || sy >= int64_t(l.width) * l.channels;
    l.inPlace = channelsOk && pixelsOk && rowsOk;
    l.rowStride = (l.height == 1 ? int64_t(l.width) * l.channels : sy) * elem;
    return l;
}

// Copies any strided layout into tight, page-aligned memory.
PixelBuffer CopyLevel(Array const &a, Level const &l)
{
    PixelBuffer buf = AllocatePixels(l.width, l.height, l.channels, l.type);
    const size_t elem = PixelTypeSize(l.type);
    const int64_t sc = a.ndim() == 3 ? a.stride(2) : 1;
    const int64_t sx = a.stride(1), sy = a.stride(0);
    auto const *src = reinterpret_cast<const std::byte *>(a.data());
    for (int y = 0; y < l.height; ++y) {
        std::byte *row = buf.data() + y * buf.rowStride;
        for (int x = 0; x < l.width; ++x)
            for (int c = 0; c < l.channels; ++c)
                std::memcpy(row + (size_t(x) * l.channels + c) * elem, src + (y * sy + x * sx + c * sc) * int64_t(elem),
                            elem);
    }
    CountCopy(buf.bytes);
    return buf;
}

uint64_t PublishArrays(std::string const &name, Array const &pixels, std::vector<Array> const &mips,
                       std::optional<bool> copy, Options const &options)
{
    Drain();
    Level top = Inspect(pixels, "pixels");
    std::vector<Level> levels;
    for (size_t i = 0; i < mips.size(); ++i) {
        Level l = Inspect(mips[i], ("mips[" + std::to_string(i) + "]").c_str());
        int w = 0, h = 0;
        MipLevelSize(top.width, top.height, static_cast<int>(i + 1), w, h);
        if (l.width != w || l.height != h)
            throw nb::value_error(("mips[" + std::to_string(i) + "]: expected " + std::to_string(w) + "x" +
                                   std::to_string(h) + ", got " + std::to_string(l.width) + "x" +
                                   std::to_string(l.height))
                                      .c_str());
        if (l.type != top.type || l.channels != top.channels)
            throw nb::value_error(
                ("mips[" + std::to_string(i) + "]: dtype and channels must match the pixels").c_str());
        levels.push_back(l);
    }

    const bool allInPlace = top.inPlace && std::all_of(levels.begin(), levels.end(), [](Level const &l) {
                                return l.inPlace;
                            });
    const bool doCopy = copy.value_or(!allInPlace);
    if (!doCopy && !allInPlace)
        throw nb::value_error("copy=False, but the array layout cannot be used in place: channels must be "
                              "contiguous within a pixel and pixels within a row (numpy.ascontiguousarray)");

    TextureDesc desc;
    Apply(options, desc);
    RawImage raw;
    raw.width = top.width;
    raw.height = top.height;
    raw.channels = top.channels;
    raw.type = top.type;
    if (doCopy) {
        // One allocation per level, owned by the version.
        auto buffers = std::make_shared<std::vector<PixelBuffer>>();
        buffers->push_back(CopyLevel(pixels, top));
        for (size_t i = 0; i < levels.size(); ++i) buffers->push_back(CopyLevel(mips[i], levels[i]));
        raw.pixels = (*buffers)[0].data();
        raw.rowStride = (*buffers)[0].rowStride;
        raw.tailPadding = (*buffers)[0].tailPadding;
        for (size_t i = 0; i < levels.size(); ++i) {
            PixelBuffer const &b = (*buffers)[i + 1];
            raw.mips.push_back({b.data(), levels[i].width, levels[i].height, b.rowStride, b.tailPadding});
        }
        desc.keepAlive = buffers;
    } else {
        raw.pixels = top.data;
        raw.rowStride = top.rowStride;
        for (Level const &l : levels) raw.mips.push_back({l.data, l.width, l.height, l.rowStride, 0});
        // nanobind's ndarray objects keep the exports (Py_buffer / DLPack
        // capsule) and with them the memory.
        PyHold held;
        held.arrays.push_back(pixels);
        held.arrays.insert(held.arrays.end(), mips.begin(), mips.end());
        desc.keepAlive = Hold(std::move(held));
    }
    desc.source = std::move(raw);
    std::string error;
    const uint64_t version = Registry::global().publish(name, std::move(desc), &error);
    if (!version) throw nb::value_error(error.c_str());
    return version;
}

// ------------------------------------------------------------ textures

// A version as seen from Python: holds the version while the object lives.
struct PyTexture {
    TexturePtr texture;
};

nb::ndarray<nb::numpy, nb::ro> LevelArray(TexturePtr const &texture, int level)
{
    Drain();
    std::optional<LevelView> view;
    PixelType type = texture->info().type;
    if (level == 0) view = texture->topLevel();
    if (!view) {
        std::span<const LevelView> levels;
        {
            nb::gil_scoped_release release; // builds mip levels or decodes
            levels = texture->levels();
        }
        // Level 0 is always the source level (read once by the build), not a
        // converted copy.
        if (level == 0) view = texture->topLevel();
        if (!view) {
            if (levels.empty()) throw nb::value_error(("cannot build levels: " + texture->buildError()).c_str());
            if (level < 0 || level >= static_cast<int>(levels.size())) throw nb::index_error("no such level");
            view = levels[level];
            type = texture->levelType();
        }
    }
    const int channels = texture->info().channels;
    const int64_t elem = static_cast<int64_t>(PixelTypeSize(type));
    if (view->rowStride % elem != 0) throw nb::value_error("the level's row stride is not a multiple of its element size");
    // The array's owner holds the version: the memory stays valid while the
    // array (or any view of it) is alive.
    auto *owner = new TexturePtr(texture);
    nb::capsule capsule(owner, [](void *p) noexcept { delete static_cast<TexturePtr *>(p); });
    const size_t shape[3] = {size_t(view->height), size_t(view->width), size_t(channels)};
    const int64_t strides[3] = {view->rowStride / elem, channels, 1};
    return nb::ndarray<nb::numpy, nb::ro>(view->data, 3, shape, capsule, strides, DlpackType(type));
}

uint64_t LevelAddress(TexturePtr const &texture, int level)
{
    if (level == 0)
        if (auto top = texture->topLevel()) return reinterpret_cast<uint64_t>(top->data);
    std::span<const LevelView> levels;
    {
        nb::gil_scoped_release release;
        levels = texture->levels();
    }
    if (level == 0)
        if (auto top = texture->topLevel()) return reinterpret_cast<uint64_t>(top->data);
    if (level < 0 || level >= static_cast<int>(levels.size())) throw nb::index_error("no such level");
    return reinterpret_cast<uint64_t>(levels[level].data);
}

char const *KindName(SourceKind kind)
{
    switch (kind) {
    case SourceKind::Raw: return "raw";
    case SourceKind::Encoded: return "encoded";
    case SourceKind::ImageBuf: return "imagebuf";
    case SourceKind::Custom: return "custom";
    }
    return "custom";
}

char const *AlphaName(AlphaMode alpha)
{
    switch (alpha) {
    case AlphaMode::None: return "none";
    case AlphaMode::Straight: return "straight";
    case AlphaMode::Premultiplied: return "premultiplied";
    }
    return "none";
}

std::optional<PyTexture> Find(std::string const &nameOrUri, uint64_t version)
{
    Drain();
    std::string name = nameOrUri;
    if (auto uri = ParseUri(nameOrUri)) {
        name = uri->name;
        if (uri->version) {
            if (version && version != uri->version) throw nb::value_error("the URI and version= disagree");
            version = uri->version;
        }
    }
    TexturePtr t = version ? Registry::global().find(name, version) : Registry::global().find(name);
    if (!t) return std::nullopt;
    return PyTexture{std::move(t)};
}

} // namespace

NB_MODULE(_memtex, m)
{
    m.doc() = "Images in host memory served to USD, Hydra and MaterialX under memtex:/<name> URIs";

    // Queued releases are dropped before the interpreter goes away; later
    // ones are leaked (see ReleaseQueue).
    nb::module_::import_("atexit").attr("register")(nb::cpp_function([] { ReleaseQueue::get().finalize(); }));

    nb::class_<PyTexture>(m, "Texture", "One immutable published version. Holds the version while alive.")
        .def_prop_ro("name", [](PyTexture const &t) { return t.texture->name(); })
        .def_prop_ro("version", [](PyTexture const &t) { return t.texture->version(); })
        .def_prop_ro("uri", [](PyTexture const &t) { return t.texture->uri(); },
                     "memtex:/<name>?v=<version>: the URI of exactly this version")
        .def_prop_ro("width", [](PyTexture const &t) { return t.texture->info().width; })
        .def_prop_ro("height", [](PyTexture const &t) { return t.texture->info().height; })
        .def_prop_ro("channels", [](PyTexture const &t) { return t.texture->info().channels; })
        .def_prop_ro("dtype", [](PyTexture const &t) { return TypeName(t.texture->info().type); })
        .def_prop_ro("color_space", [](PyTexture const &t) { return t.texture->desc().colorSpace; })
        .def_prop_ro("alpha", [](PyTexture const &t) { return AlphaName(t.texture->desc().alpha); })
        .def_prop_ro("kind", [](PyTexture const &t) { return KindName(t.texture->kind()); })
        .def_prop_ro("provided_levels", [](PyTexture const &t) { return t.texture->info().providedLevels; })
        .def_prop_ro("level_count", [](PyTexture const &t) { return t.texture->levelCount(); })
        .def_prop_ro("levels_ready", [](PyTexture const &t) { return t.texture->levelsReady(); })
        .def("level", [](PyTexture const &t, int level) { return LevelArray(t.texture, level); }, nb::arg("level") = 0,
             "A read-only numpy view of a level (height, width, channels), without a copy. Level 0 is the "
             "source level in the source type (for raw pixels, the published memory); other levels are built "
             "on first use.")
        .def("address", [](PyTexture const &t, int level) { return LevelAddress(t.texture, level); },
             nb::arg("level") = 0, "Address of the first pixel of a level.")
        .def("__repr__", [](PyTexture const &t) {
            auto const &i = t.texture->info();
            return "<memtex.Texture " + t.texture->uri() + " " + std::to_string(i.width) + "x" +
                   std::to_string(i.height) + "x" + std::to_string(i.channels) + " " + TypeName(i.type) + ">";
        });

    m.def(
        "publish",
        [](std::string const &name, Array pixels, std::vector<Array> mips, std::optional<bool> copy,
           std::string colorSpace, std::string alpha, std::optional<std::string> mipMode,
           std::optional<std::string> mipFilter, bool eager) {
            return PublishArrays(name, pixels, mips, copy, {colorSpace, alpha, mipMode, mipFilter, eager});
        },
        nb::arg("name"), nb::arg("pixels").noconvert(), nb::kw_only(), nb::arg("mips") = std::vector<Array>{},
        nb::arg("copy") = nb::none(), nb::arg("color_space") = "", nb::arg("alpha") = "none",
        nb::arg("mip_mode") = nb::none(), nb::arg("mip_filter") = nb::none(), nb::arg("eager") = false,
        "Publishes an image (numpy array, buffer-protocol object or DLPack tensor of shape (h, w) or (h, w, c), "
        "dtype uint8/uint16/float16/float32) as a new version of `name` and returns the version.\n\n"
        "The version references the array's memory (no copy) and keeps the array alive until its last reader "
        "is gone. copy=None copies only layouts that cannot be used in place, copy=True always copies, "
        "copy=False raises instead of copying. `mips` are levels 1..n (each half the previous size).");

    m.def(
        "update",
        [](std::string const &name, Array pixels, std::vector<Array> mips, std::optional<bool> copy,
           std::string colorSpace, std::string alpha, std::optional<std::string> mipMode,
           std::optional<std::string> mipFilter, bool eager) {
            if (!Registry::global().find(name)) throw nb::key_error(("\"" + name + "\" is not published").c_str());
            return PublishArrays(name, pixels, mips, copy, {colorSpace, alpha, mipMode, mipFilter, eager});
        },
        nb::arg("name"), nb::arg("pixels").noconvert(), nb::kw_only(), nb::arg("mips") = std::vector<Array>{},
        nb::arg("copy") = nb::none(), nb::arg("color_space") = "", nb::arg("alpha") = "none",
        nb::arg("mip_mode") = nb::none(), nb::arg("mip_filter") = nb::none(), nb::arg("eager") = false,
        "Like publish(), for a name that is already published (KeyError otherwise).");

    m.def(
        "publish_encoded",
        [](std::string const &name, nb::ndarray<nb::ro, nb::device::cpu> data, std::string format,
           std::string colorSpace, std::string alpha, std::optional<std::string> mipMode,
           std::optional<std::string> mipFilter, bool eager) {
            Drain();
            if (data.itemsize() != 1 || data.ndim() != 1 || (data.shape(0) > 1 && data.stride(0) != 1))
                throw nb::value_error("data: expected contiguous bytes (bytes, bytearray, memoryview, uint8 array)");
            TextureDesc desc;
            Apply({colorSpace, alpha, mipMode, mipFilter, eager}, desc);
            desc.source = EncodedImage{data.data(), data.shape(0), format};
            desc.keepAlive = Hold(PyHold{{data}, {}});
            std::string error;
            const uint64_t version = Registry::global().publish(name, std::move(desc), &error);
            if (!version) throw nb::value_error(error.c_str());
            return version;
        },
        nb::arg("name"), nb::arg("data").noconvert(), nb::kw_only(), nb::arg("format") = "",
        nb::arg("color_space") = "", nb::arg("alpha") = "none", nb::arg("mip_mode") = nb::none(),
        nb::arg("mip_filter") = nb::none(), nb::arg("eager") = false,
        "Publishes the bytes of an encoded image file (PNG, EXR, TIFF/.tx, ...) without copying them. "
        "format: OpenImageIO format name or extension; empty: the name's extension.");

    m.def(
        "publish_address",
        [](std::string const &name, uint64_t address, int width, int height, int channels, std::string dtype,
           int64_t rowStride, nb::object owner, std::string colorSpace, std::string alpha,
           std::optional<std::string> mipMode, std::optional<std::string> mipFilter, bool eager) {
            Drain();
            if (!address) throw nb::value_error("null address");
            TextureDesc desc;
            Apply({colorSpace, alpha, mipMode, mipFilter, eager}, desc);
            RawImage raw;
            raw.width = width;
            raw.height = height;
            raw.channels = channels;
            raw.type = ParseType(dtype);
            raw.pixels = reinterpret_cast<const void *>(address);
            raw.rowStride = rowStride;
            desc.source = raw;
            if (!owner.is_none()) desc.keepAlive = Hold(PyHold{{}, owner});
            std::string error;
            const uint64_t version = Registry::global().publish(name, std::move(desc), &error);
            if (!version) throw nb::value_error(error.c_str());
            return version;
        },
        nb::arg("name"), nb::arg("address"), nb::arg("width"), nb::arg("height"), nb::arg("channels"),
        nb::arg("dtype"), nb::kw_only(), nb::arg("row_stride") = 0, nb::arg("owner") = nb::none(),
        nb::arg("color_space") = "", nb::arg("alpha") = "none", nb::arg("mip_mode") = nb::none(),
        nb::arg("mip_filter") = nb::none(), nb::arg("eager") = false,
        "Publishes pixels at a raw address (for memory owned by other bindings). `owner` is kept alive with "
        "the version; the memory must stay valid and unchanged while it is.");

    m.def(
        "bump",
        [](std::string const &name) {
            Drain();
            TexturePtr current = Registry::global().find(name);
            if (!current) throw nb::key_error(("\"" + name + "\" is not published").c_str());
            TextureDesc desc = current->desc();
            if (desc.onRelease) {
                // The callback belongs to the old version; the new one keeps
                // the old one alive so the callback still runs last.
                desc.onRelease = nullptr;
                desc.keepAlive = current;
            }
            std::string error;
            const uint64_t version = Registry::global().publish(name, std::move(desc), &error);
            if (!version) throw nb::value_error(error.c_str());
            return version;
        },
        nb::arg("name"),
        "Publishes the current version's memory again as a new version (new URI, levels rebuilt) and returns "
        "it. For memory changed in place: every reader of every version sharing that memory sees the change, "
        "so prefer publishing a new array when readers may be active.");

    m.def(
        "remove",
        [](std::string const &name) {
            Drain();
            return Registry::global().remove(name);
        },
        nb::arg("name"), "Removes `name`. Versions still held by readers stay valid until released.");

    m.def(
        "find", [](std::string const &name, uint64_t version) { return Find(name, version); }, nb::arg("name"),
        nb::arg("version") = 0,
        "The current version of a name (or of a memtex: URI), or exactly `version` while a reader holds it. "
        "None when not found.");

    m.def(
        "list",
        [] {
            Drain();
            std::vector<PyTexture> out;
            for (TexturePtr &t : Registry::global().list()) out.push_back({std::move(t)});
            return out;
        },
        "The current version of every published name.");

    m.def(
        "registry_id", [] { return Registry::global().id(); },
        "Random id of this copy of the memtex core's global registry. Two memtex copies loaded into one "
        "process (for example one next to the Python module and another next to the USD plugins) have "
        "different ids and different registries: textures published in one are not found in the other. "
        "Compare with the id arMemtex prints when TF_DEBUG=MEMTEX_AR is set.");

    m.def(
        "names",
        [] {
            Drain();
            std::vector<std::string> out;
            for (TexturePtr const &t : Registry::global().list()) out.push_back(t->name());
            std::sort(out.begin(), out.end());
            return out;
        },
        "Sorted names of every published texture.");

    m.def("make_uri", [](std::string_view name, uint64_t version) { return MakeUri(name, version); },
          nb::arg("name"), nb::arg("version") = 0, "memtex:/<name>, or memtex:/<name>?v=<version>.");
    m.def(
        "parse_uri",
        [](std::string_view uri) -> std::optional<std::pair<std::string, uint64_t>> {
            auto parsed = ParseUri(uri);
            if (!parsed) return std::nullopt;
            return std::make_pair(parsed->name, parsed->version);
        },
        nb::arg("uri"), "(name, version) of a memtex: URI (version 0: current), or None.");

    m.def(
        "stats",
        [] {
            Stats s = GetStats();
            nb::dict d;
            d["copies"] = s.copies;
            d["bytes_copied"] = s.bytesCopied;
            d["allocations"] = s.allocations;
            d["bytes_allocated"] = s.bytesAllocated;
            d["mip_builds"] = s.mipBuilds;
            d["levels_built"] = s.levelsBuilt;
            return d;
        },
        "Process-wide counters of the copies and allocations memtex made.");
    m.def("reset_stats", [] { ResetStats(); });

    m.def(
        "collect",
        [] {
            Drain();
            return ReleaseQueue::get().pendingCount();
        },
        "Drops the Python references released by other threads since the last call into memtex "
        "(the interpreter also does it on its own). Returns how many are still queued.");

    // Test hook: removes `name` and drops the last reference to its version
    // on a thread that does not hold the GIL, as a renderer thread would.
    // Returns the number of queued releases right after.
    m.def("_remove_on_thread", [](std::string const &name) {
        TexturePtr texture = Registry::global().find(name);
        if (!texture) throw nb::key_error(("\"" + name + "\" is not published").c_str());
        Registry::global().remove(name);
        {
            nb::gil_scoped_release release;
            std::thread([texture = std::move(texture)]() mutable { texture.reset(); }).join();
        }
        return ReleaseQueue::get().pendingCount();
    });
}
