#include "ql32/graphics/window_manager.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace ql32::graphics {
namespace {

std::size_t checkedPixelCount(std::uint32_t width, std::uint32_t height) {
    if (width == 0 || height == 0)
        throw std::invalid_argument("canvas dimensions must be positive");
    if (width > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()) ||
        height > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()))
        throw std::out_of_range("canvas dimensions exceed supported coordinates");
    const auto count = static_cast<std::uint64_t>(width) * height;
    if (count > std::numeric_limits<std::size_t>::max())
        throw std::length_error("canvas exceeds addressable memory");
    return static_cast<std::size_t>(count);
}

std::uint16_t colorCount(PixelDepth depth) {
    switch (depth) {
    case PixelDepth::One: return 2;
    case PixelDepth::Four: return 16;
    case PixelDepth::Eight: return 256;
    }
    throw std::invalid_argument("pixel depth must be 1, 4, or 8 bits");
}

std::size_t checkedCanvasBytes(std::uint32_t width, std::uint32_t height,
                               PixelDepth depth) {
    const std::uint64_t pixels = checkedPixelCount(width, height);
    const auto bits = static_cast<std::uint8_t>(depth);
    (void)colorCount(depth);
    if (pixels > (std::numeric_limits<std::uint64_t>::max() - 7) / bits)
        throw std::length_error("canvas exceeds addressable memory");
    const std::uint64_t bytes = (pixels * bits + 7) / 8;
    if (bytes > std::numeric_limits<std::size_t>::max())
        throw std::length_error("canvas exceeds addressable memory");
    return static_cast<std::size_t>(bytes);
}

ColorIndex colorMask(PixelDepth depth) {
    return static_cast<ColorIndex>(colorCount(depth) - 1);
}

std::array<std::uint8_t, 5> glyph(char character) {
    switch (character) {
    case 'A': return {0x7E, 0x11, 0x11, 0x11, 0x7E};
    case 'B': return {0x7F, 0x49, 0x49, 0x49, 0x36};
    case 'C': return {0x3E, 0x41, 0x41, 0x41, 0x22};
    case 'D': return {0x7F, 0x41, 0x41, 0x22, 0x1C};
    case 'E': return {0x7F, 0x49, 0x49, 0x49, 0x41};
    case 'F': return {0x7F, 0x09, 0x09, 0x09, 0x01};
    case 'G': return {0x3E, 0x41, 0x49, 0x49, 0x7A};
    case 'H': return {0x7F, 0x08, 0x08, 0x08, 0x7F};
    case 'I': return {0x00, 0x41, 0x7F, 0x41, 0x00};
    case 'J': return {0x20, 0x40, 0x41, 0x3F, 0x01};
    case 'K': return {0x7F, 0x08, 0x14, 0x22, 0x41};
    case 'L': return {0x7F, 0x40, 0x40, 0x40, 0x40};
    case 'M': return {0x7F, 0x02, 0x0C, 0x02, 0x7F};
    case 'N': return {0x7F, 0x04, 0x08, 0x10, 0x7F};
    case 'O': return {0x3E, 0x41, 0x41, 0x41, 0x3E};
    case 'P': return {0x7F, 0x09, 0x09, 0x09, 0x06};
    case 'Q': return {0x3E, 0x41, 0x51, 0x21, 0x5E};
    case 'R': return {0x7F, 0x09, 0x19, 0x29, 0x46};
    case 'S': return {0x46, 0x49, 0x49, 0x49, 0x31};
    case 'T': return {0x01, 0x01, 0x7F, 0x01, 0x01};
    case 'U': return {0x3F, 0x40, 0x40, 0x40, 0x3F};
    case 'V': return {0x1F, 0x20, 0x40, 0x20, 0x1F};
    case 'W': return {0x3F, 0x40, 0x38, 0x40, 0x3F};
    case 'X': return {0x63, 0x14, 0x08, 0x14, 0x63};
    case 'Y': return {0x07, 0x08, 0x70, 0x08, 0x07};
    case 'Z': return {0x61, 0x51, 0x49, 0x45, 0x43};
    case 'a': return {0x20, 0x54, 0x54, 0x54, 0x78};
    case 'b': return {0x7F, 0x48, 0x44, 0x44, 0x38};
    case 'c': return {0x38, 0x44, 0x44, 0x44, 0x20};
    case 'd': return {0x38, 0x44, 0x44, 0x48, 0x7F};
    case 'e': return {0x38, 0x54, 0x54, 0x54, 0x18};
    case 'f': return {0x08, 0x7E, 0x09, 0x01, 0x02};
    case 'g': return {0x0C, 0x52, 0x52, 0x52, 0x3E};
    case 'h': return {0x7F, 0x08, 0x04, 0x04, 0x78};
    case 'i': return {0x00, 0x44, 0x7D, 0x40, 0x00};
    case 'j': return {0x20, 0x40, 0x44, 0x3D, 0x00};
    case 'k': return {0x7F, 0x10, 0x28, 0x44, 0x00};
    case 'l': return {0x00, 0x41, 0x7F, 0x40, 0x00};
    case 'm': return {0x7C, 0x04, 0x18, 0x04, 0x78};
    case 'n': return {0x7C, 0x08, 0x04, 0x04, 0x78};
    case 'o': return {0x38, 0x44, 0x44, 0x44, 0x38};
    case 'p': return {0x7C, 0x14, 0x14, 0x14, 0x08};
    case 'q': return {0x08, 0x14, 0x14, 0x18, 0x7C};
    case 'r': return {0x7C, 0x08, 0x04, 0x04, 0x08};
    case 's': return {0x48, 0x54, 0x54, 0x54, 0x20};
    case 't': return {0x04, 0x3F, 0x44, 0x40, 0x20};
    case 'u': return {0x3C, 0x40, 0x40, 0x20, 0x7C};
    case 'v': return {0x1C, 0x20, 0x40, 0x20, 0x1C};
    case 'w': return {0x3C, 0x40, 0x30, 0x40, 0x3C};
    case 'x': return {0x44, 0x28, 0x10, 0x28, 0x44};
    case 'y': return {0x0C, 0x50, 0x50, 0x50, 0x3C};
    case 'z': return {0x44, 0x64, 0x54, 0x4C, 0x44};
    case '0': return {0x3E, 0x51, 0x49, 0x45, 0x3E};
    case '1': return {0x00, 0x42, 0x7F, 0x40, 0x00};
    case '2': return {0x42, 0x61, 0x51, 0x49, 0x46};
    case '3': return {0x21, 0x41, 0x45, 0x4B, 0x31};
    case '4': return {0x18, 0x14, 0x12, 0x7F, 0x10};
    case '5': return {0x27, 0x45, 0x45, 0x45, 0x39};
    case '6': return {0x3C, 0x4A, 0x49, 0x49, 0x30};
    case '7': return {0x01, 0x71, 0x09, 0x05, 0x03};
    case '8': return {0x36, 0x49, 0x49, 0x49, 0x36};
    case '9': return {0x06, 0x49, 0x49, 0x29, 0x1E};
    case '.': return {0x00, 0x60, 0x60, 0x00, 0x00};
    case ',': return {0x00, 0x40, 0x20, 0x00, 0x00};
    case ':': return {0x00, 0x36, 0x36, 0x00, 0x00};
    case ';': return {0x00, 0x56, 0x36, 0x00, 0x00};
    case '!': return {0x00, 0x00, 0x5F, 0x00, 0x00};
    case '?': return {0x02, 0x01, 0x51, 0x09, 0x06};
    case '@': return {0x3E, 0x41, 0x5D, 0x55, 0x1E};
    case '$': return {0x22, 0x49, 0x7F, 0x49, 0x22};
    case '%': return {0x63, 0x13, 0x08, 0x64, 0x63};
    case '^': return {0x04, 0x02, 0x01, 0x02, 0x04};
    case '&': return {0x36, 0x49, 0x55, 0x22, 0x50};
    case '-': return {0x08, 0x08, 0x08, 0x08, 0x08};
    case '_': return {0x40, 0x40, 0x40, 0x40, 0x40};
    case '+': return {0x08, 0x08, 0x3E, 0x08, 0x08};
    case '=': return {0x14, 0x14, 0x14, 0x14, 0x14};
    case '/': return {0x20, 0x10, 0x08, 0x04, 0x02};
    case '\\': return {0x02, 0x04, 0x08, 0x10, 0x20};
    case '(': return {0x00, 0x1C, 0x22, 0x41, 0x00};
    case ')': return {0x00, 0x41, 0x22, 0x1C, 0x00};
    case '[': return {0x00, 0x7F, 0x41, 0x41, 0x00};
    case ']': return {0x00, 0x41, 0x41, 0x7F, 0x00};
    case '<': return {0x08, 0x14, 0x22, 0x41, 0x00};
    case '>': return {0x00, 0x41, 0x22, 0x14, 0x08};
    case '"': return {0x00, 0x07, 0x00, 0x07, 0x00};
    case '\'': return {0x00, 0x05, 0x03, 0x00, 0x00};
    case '`': return {0x03, 0x04, 0x08, 0x00, 0x00};
    case '{': return {0x08, 0x36, 0x41, 0x41, 0x00};
    case '|': return {0x00, 0x00, 0x7F, 0x00, 0x00};
    case '}': return {0x00, 0x41, 0x41, 0x36, 0x08};
    case '~': return {0x08, 0x04, 0x08, 0x10, 0x08};
    case '*': return {0x14, 0x08, 0x3E, 0x08, 0x14};
    case '#': return {0x14, 0x7F, 0x14, 0x7F, 0x14};
    case ' ': return {0, 0, 0, 0, 0};
    default: return {0x7F, 0x41, 0x5D, 0x41, 0x7F};
    }
}

} // namespace

std::array<std::uint8_t, 5> classicGlyphColumns(char character) {
    return glyph(character);
}

CanvasArena::Block& CanvasArena::find(std::uint64_t handle) {
    const auto found = std::find_if(blocks_.begin(), blocks_.end(),
        [handle](const Block& block) { return block.handle == handle; });
    if (found == blocks_.end()) throw std::out_of_range("unknown canvas arena handle");
    return *found;
}

const CanvasArena::Block& CanvasArena::find(std::uint64_t handle) const {
    const auto found = std::find_if(blocks_.begin(), blocks_.end(),
        [handle](const Block& block) { return block.handle == handle; });
    if (found == blocks_.end()) throw std::out_of_range("unknown canvas arena handle");
    return *found;
}

std::uint64_t CanvasArena::allocate(std::size_t bytes) {
    if (bytes == 0)
        throw std::invalid_argument("canvas storage must be positive");
    if (nextHandle_ == 0) throw std::overflow_error("canvas arena handles exhausted");
    std::vector<std::uint8_t> storage(bytes, 0);
    const auto handle = nextHandle_;
    blocks_.push_back({handle, std::move(storage)});
    ++nextHandle_;
    return handle;
}

void CanvasArena::release(std::uint64_t handle) noexcept {
    const auto found = std::find_if(blocks_.begin(), blocks_.end(),
        [handle](const Block& block) { return block.handle == handle; });
    if (found == blocks_.end()) return;
    blocks_.erase(found);
}

void CanvasArena::replace(std::uint64_t handle, std::vector<std::uint8_t>&& bytes) {
    auto& target = find(handle);
    if (bytes.empty()) throw std::runtime_error("canvas dimensions must be positive");

    // The replacement is fully populated by IndexedCanvas before this point.
    // vector::swap is non-throwing: the old pixels remain live until the
    // replacement is ready, then are released after the commit.
    target.bytes.swap(bytes);
    std::vector<std::uint8_t>().swap(bytes);
}

std::size_t CanvasArena::capacity(std::uint64_t handle) const noexcept {
    const auto found = std::find_if(blocks_.begin(), blocks_.end(),
        [handle](const Block& block) { return block.handle == handle; });
    return found == blocks_.end() ? 0 : found->bytes.capacity();
}

bool CanvasArena::resizeInPlace(std::uint64_t handle, std::size_t bytes) noexcept {
    const auto found = std::find_if(blocks_.begin(), blocks_.end(),
        [handle](const Block& block) { return block.handle == handle; });
    if (found == blocks_.end() || bytes == 0 || bytes > found->bytes.capacity())
        return false;
    found->bytes.resize(bytes, 0);
    return true;
}

void CanvasArena::trim(std::uint64_t handle) noexcept {
    const auto found = std::find_if(blocks_.begin(), blocks_.end(),
        [handle](const Block& block) { return block.handle == handle; });
    if (found == blocks_.end()) return;
    auto& bytes = found->bytes;
    const auto spare = bytes.capacity() - bytes.size();
    if (spare < 64 || spare < bytes.capacity() / 4) return;
    // shrink_to_fit briefly holds the smaller copy beside the old block.
    if (memoryProbe_ && memoryProbe_() < bytes.size()) return;
    try {
        bytes.shrink_to_fit();
    } catch (...) {
        // Keeping the larger block is always valid.
    }
}

void CanvasArena::reallocateDiscard(std::uint64_t handle, std::size_t bytes) {
    auto& target = find(handle);
    if (bytes == 0) throw std::runtime_error("canvas dimensions must be positive");
    const auto previous = target.bytes.size();
    std::vector<std::uint8_t>().swap(target.bytes);
    try {
        target.bytes.assign(bytes, 0);
    } catch (...) {
        try { target.bytes.assign(previous, 0); } catch (...) {}
        throw;
    }
}

bool CanvasArena::lowMemoryFor(std::size_t bytes) const {
    return memoryProbe_ && memoryProbe_() < bytes;
}

void CanvasArena::reportResize(CanvasResizePhase phase, std::size_t oldBytes,
                               std::size_t newBytes) const noexcept {
    if (!resizeObserver_) return;
    try {
        resizeObserver_(phase, oldBytes, newBytes);
    } catch (...) {
        // Diagnostic observers must not affect canvas resize semantics.
    }
}

std::uint8_t* CanvasArena::data(std::uint64_t handle) noexcept {
    const auto found = std::find_if(blocks_.begin(), blocks_.end(),
        [handle](const Block& block) { return block.handle == handle; });
    return found == blocks_.end() ? nullptr : found->bytes.data();
}

const std::uint8_t* CanvasArena::data(std::uint64_t handle) const noexcept {
    const auto found = std::find_if(blocks_.begin(), blocks_.end(),
        [handle](const Block& block) { return block.handle == handle; });
    return found == blocks_.end() ? nullptr : found->bytes.data();
}

std::size_t CanvasArena::size(std::uint64_t handle) const noexcept {
    const auto found = std::find_if(blocks_.begin(), blocks_.end(),
        [handle](const Block& block) { return block.handle == handle; });
    return found == blocks_.end() ? 0 : found->bytes.size();
}

IndexedCanvas::IndexedCanvas(std::uint32_t width, std::uint32_t height,
                             PixelDepth depth, const CanvasRasterOps* rasterOps)
    : IndexedCanvas(width, height, depth, nullptr, rasterOps) {}

IndexedCanvas::IndexedCanvas(std::uint32_t width, std::uint32_t height, PixelDepth depth,
                             CanvasArena* arena, const CanvasRasterOps* rasterOps)
    : width_(width), height_(height), depth_(depth),
      ink_(std::min<ColorIndex>(7, colorMask(depth))), arena_(arena),
      rasterOps_(rasterOps) {
    const auto bytes = checkedCanvasBytes(width, height, depth);
    if (arena_) {
        arenaHandle_ = arena_->allocate(bytes);
        arenaPixels_ = arena_->data(arenaHandle_);
    }
    else pixels_.assign(bytes, 0);
}

IndexedCanvas::~IndexedCanvas() {
    if (arena_ && arenaHandle_) arena_->release(arenaHandle_);
}

IndexedCanvas::IndexedCanvas(IndexedCanvas&& other) noexcept
    : width_(other.width_), height_(other.height_), depth_(other.depth_),
      ink_(other.ink_), paper_(other.paper_), overMode_(other.overMode_),
      arena_(other.arena_),
      rasterOps_(other.rasterOps_),
      arenaHandle_(other.arenaHandle_), arenaPixels_(other.arenaPixels_),
      pixels_(std::move(other.pixels_)) {
    other.arena_ = nullptr;
    other.arenaHandle_ = 0;
    other.arenaPixels_ = nullptr;
}

IndexedCanvas& IndexedCanvas::operator=(IndexedCanvas&& other) noexcept {
    if (this == &other) return *this;
    if (arena_ && arenaHandle_) arena_->release(arenaHandle_);
    width_ = other.width_;
    height_ = other.height_;
    depth_ = other.depth_;
    ink_ = other.ink_;
    paper_ = other.paper_;
    overMode_ = other.overMode_;
    arena_ = other.arena_;
    rasterOps_ = other.rasterOps_;
    arenaHandle_ = other.arenaHandle_;
    arenaPixels_ = other.arenaPixels_;
    pixels_ = std::move(other.pixels_);
    other.arena_ = nullptr;
    other.arenaHandle_ = 0;
    other.arenaPixels_ = nullptr;
    return *this;
}

std::uint8_t* IndexedCanvas::pixelData() noexcept {
    return arena_ ? arenaPixels_ : pixels_.data();
}

const std::uint8_t* IndexedCanvas::pixelData() const noexcept {
    return arena_ ? arenaPixels_ : pixels_.data();
}

std::size_t IndexedCanvas::storageBytes() const noexcept {
    return arena_ ? arena_->size(arenaHandle_) : pixels_.size();
}

CanvasBufferView IndexedCanvas::bufferView() noexcept {
    const auto stride = depth_ == PixelDepth::Eight ? width_ :
        depth_ == PixelDepth::Four ? ((width_ & 1u) ? 0u : width_ / 2u) :
        ((width_ & 7u) ? 0u : width_ / 8u);
    return {pixelData(), width_, height_, stride, depth_, ink_, paper_, overMode_};
}

std::uint16_t IndexedCanvas::paletteSize() const noexcept {
    return static_cast<std::uint16_t>(colorMask(depth_)) + 1;
}

ColorIndex IndexedCanvas::readPixel(std::size_t index) const noexcept {
    switch (depth_) {
    case PixelDepth::One: {
        const auto shift = 7u - static_cast<unsigned>(index & 7u);
        return static_cast<ColorIndex>((pixelData()[index >> 3u] >> shift) & 1u);
    }
    case PixelDepth::Four: {
        const auto shift = (index & 1u) == 0 ? 4u : 0u;
        return static_cast<ColorIndex>((pixelData()[index >> 1u] >> shift) & 0x0Fu);
    }
    case PixelDepth::Eight:
        return pixelData()[index];
    }
    return 0;
}

void IndexedCanvas::writePixel(std::size_t index, ColorIndex color) noexcept {
    switch (depth_) {
    case PixelDepth::One: {
        const auto shift = 7u - static_cast<unsigned>(index & 7u);
        const auto mask = static_cast<ColorIndex>(1u << shift);
        pixelData()[index >> 3u] = static_cast<ColorIndex>(
            (pixelData()[index >> 3u] & static_cast<ColorIndex>(~mask)) |
            static_cast<ColorIndex>((color & 1u) << shift));
        break;
    }
    case PixelDepth::Four: {
        const auto shift = (index & 1u) == 0 ? 4u : 0u;
        const auto mask = static_cast<ColorIndex>(0x0Fu << shift);
        pixelData()[index >> 1u] = static_cast<ColorIndex>(
            (pixelData()[index >> 1u] & static_cast<ColorIndex>(~mask)) |
            static_cast<ColorIndex>((color & 0x0Fu) << shift));
        break;
    }
    case PixelDepth::Eight:
        pixelData()[index] = color;
        break;
    }
}

void IndexedCanvas::copyPixelsTo(std::uint32_t y, std::uint32_t x,
                                 std::uint32_t width,
                                 ColorIndex* destination) const noexcept {
    const auto sourceIndex = static_cast<std::size_t>(y) * width_ + x;
    const auto* source = pixelData();
    switch (depth_) {
    case PixelDepth::Eight:
        std::memcpy(destination, source + sourceIndex, width);
        return;
    case PixelDepth::Four: {
        auto index = sourceIndex;
        auto remaining = width;
        if ((index & 1u) != 0 && remaining != 0) {
            destination[0] = static_cast<ColorIndex>(source[index >> 1u] & 0x0Fu);
            ++destination;
            ++index;
            --remaining;
        }
        while (remaining >= 2) {
            const auto packed = source[index >> 1u];
            destination[0] = static_cast<ColorIndex>(packed >> 4u);
            destination[1] = static_cast<ColorIndex>(packed & 0x0Fu);
            destination += 2;
            index += 2;
            remaining -= 2;
        }
        if (remaining != 0)
            destination[0] = static_cast<ColorIndex>(source[index >> 1u] >> 4u);
        return;
    }
    case PixelDepth::One: {
        auto index = sourceIndex;
        auto remaining = width;
        while (remaining != 0 && (index & 7u) != 0) {
            *destination++ = readPixel(index++);
            --remaining;
        }
        while (remaining >= 8) {
            const auto bits = source[index >> 3u];
            for (unsigned bit = 0; bit < 8; ++bit)
                destination[bit] = static_cast<ColorIndex>((bits >> (7u - bit)) & 1u);
            destination += 8;
            index += 8;
            remaining -= 8;
        }
        while (remaining != 0) {
            *destination++ = readPixel(index++);
            --remaining;
        }
        return;
    }
    }
}

void IndexedCanvas::setDepth(PixelDepth depth) {
    if (depth == depth_) return;
    (void)colorCount(depth);
    std::vector<ColorIndex> converted(checkedCanvasBytes(width_, height_, depth), 0);
    const auto mask = colorMask(depth);
    for (std::size_t index = 0; index < static_cast<std::size_t>(width_) * height_; ++index) {
        const auto color = static_cast<ColorIndex>(readPixel(index) & mask);
        switch (depth) {
        case PixelDepth::One: {
            const auto shift = 7u - static_cast<unsigned>(index & 7u);
            converted[index >> 3u] |= static_cast<ColorIndex>((color & 1u) << shift);
            break;
        }
        case PixelDepth::Four: {
            const auto shift = (index & 1u) == 0 ? 4u : 0u;
            converted[index >> 1u] |= static_cast<ColorIndex>((color & 0x0Fu) << shift);
            break;
        }
        case PixelDepth::Eight:
            converted[index] = color;
            break;
        }
    }
    if (arena_) {
        arena_->replace(arenaHandle_, std::move(converted));
        arenaPixels_ = arena_->data(arenaHandle_);
    } else {
        pixels_.swap(converted);
    }
    depth_ = depth;
    ink_ &= mask;
    paper_ &= mask;
}

void IndexedCanvas::setInk(ColorIndex color) {
    if (color >= paletteSize()) throw std::out_of_range("ink index exceeds window palette");
    ink_ = color;
}

void IndexedCanvas::setPaper(ColorIndex color) {
    if (color >= paletteSize()) throw std::out_of_range("paper index exceeds window palette");
    paper_ = color;
}

void IndexedCanvas::clear() {
    if (rasterOps_ && rasterOps_->clear(bufferView())) return;
    if (depth_ == PixelDepth::Eight) {
        std::fill(pixelData(), pixelData() + storageBytes(), paper_);
    } else if (depth_ == PixelDepth::Four) {
        std::fill(pixelData(), pixelData() + storageBytes(),
                  static_cast<ColorIndex>((paper_ << 4u) | paper_));
    } else {
        std::fill(pixelData(), pixelData() + storageBytes(), paper_ ? 0xFFu : 0x00u);
    }
}

void IndexedCanvas::plotSpan(std::size_t firstPixel, std::size_t pixelCount) {
    if (pixelCount == 0) return;
    if (overMode_ == OverMode::Invert) {
        for (std::size_t offset = 0; offset < pixelCount; ++offset) {
            const auto index = firstPixel + offset;
            writePixel(index, static_cast<ColorIndex>(
                (readPixel(index) ^ ink_) & colorMask(depth_)));
        }
        return;
    }

    const auto color = overMode_ == OverMode::Clear ? paper_ : ink_;
    auto* pixels = pixelData();
    if (depth_ == PixelDepth::Eight) {
        std::memset(pixels + firstPixel, color, pixelCount);
        return;
    }
    if (depth_ == PixelDepth::Four) {
        auto index = firstPixel;
        auto remaining = pixelCount;
        if ((index & 1u) != 0) {
            writePixel(index++, color);
            --remaining;
        }
        const auto byteCount = remaining / 2;
        if (byteCount != 0) {
            const auto packed = static_cast<std::uint8_t>((color << 4u) | color);
            std::memset(pixels + index / 2, packed, byteCount);
            index += byteCount * 2;
            remaining -= byteCount * 2;
        }
        if (remaining != 0) writePixel(index, color);
        return;
    }

    for (std::size_t offset = 0; offset < pixelCount; ++offset)
        writePixel(firstPixel + offset, color);
}

void IndexedCanvas::scrollUp(std::uint32_t pixelRows) {
    if (pixelRows == 0) return;
    if (rasterOps_ && rasterOps_->scrollUp(bufferView(), pixelRows)) return;
    if (pixelRows >= height_) {
        clear();
        return;
    }
    const auto remaining = height_ - pixelRows;
    const auto totalPixels = static_cast<std::size_t>(width_) * height_;
    const auto skippedPixels = static_cast<std::size_t>(width_) * pixelRows;
    if (depth_ == PixelDepth::Eight) {
        auto* pixels = pixelData();
        std::memmove(pixels, pixels + skippedPixels, totalPixels - skippedPixels);
        std::memset(pixels + totalPixels - skippedPixels, paper_, skippedPixels);
        return;
    }
    if (depth_ == PixelDepth::Four &&
        (totalPixels & 1u) == 0 && (skippedPixels & 1u) == 0) {
        auto* pixels = pixelData();
        const auto remainingBytes = (totalPixels - skippedPixels) / 2;
        const auto skippedBytes = skippedPixels / 2;
        std::memmove(pixels, pixels + skippedBytes, remainingBytes);
        const auto packedPaper = static_cast<std::uint8_t>((paper_ << 4u) | paper_);
        std::memset(pixels + remainingBytes, packedPaper, skippedBytes);
        return;
    }
    if (depth_ == PixelDepth::One &&
        (totalPixels & 7u) == 0 && (skippedPixels & 7u) == 0) {
        auto* pixels = pixelData();
        const auto remainingBytes = (totalPixels - skippedPixels) / 8;
        const auto skippedBytes = skippedPixels / 8;
        std::memmove(pixels, pixels + skippedBytes, remainingBytes);
        std::memset(pixels + remainingBytes, paper_ ? 0xFF : 0x00, skippedBytes);
        return;
    }
    for (std::uint32_t y = 0; y < remaining; ++y)
        for (std::uint32_t x = 0; x < width_; ++x) {
            const auto source = static_cast<std::size_t>(y + pixelRows) * width_ + x;
            const auto target = static_cast<std::size_t>(y) * width_ + x;
            writePixel(target, readPixel(source));
        }
    for (std::uint32_t y = remaining; y < height_; ++y)
        for (std::uint32_t x = 0; x < width_; ++x)
            writePixel(static_cast<std::size_t>(y) * width_ + x, paper_);
}

void IndexedCanvas::fillSpan(std::size_t firstPixel, std::size_t pixelCount,
                             ColorIndex color) {
    if (pixelCount == 0) return;
    auto* pixels = pixelData();
    if (depth_ == PixelDepth::Eight) {
        std::memset(pixels + firstPixel, color, pixelCount);
        return;
    }
    const std::size_t perByte = depth_ == PixelDepth::Four ? 2 : 8;
    auto index = firstPixel;
    auto remaining = pixelCount;
    while (remaining != 0 && (index % perByte) != 0) {
        writePixel(index++, color);
        --remaining;
    }
    const auto bytes = remaining / perByte;
    if (bytes != 0) {
        const auto packed = depth_ == PixelDepth::Four
            ? static_cast<std::uint8_t>((color << 4u) | color)
            : static_cast<std::uint8_t>(color ? 0xFFu : 0x00u);
        std::memset(pixels + index / perByte, packed, bytes);
        index += bytes * perByte;
        remaining -= bytes * perByte;
    }
    while (remaining-- != 0) writePixel(index++, color);
}

namespace {
inline ColorIndex combine(CopyOp op, ColorIndex destination, ColorIndex source) noexcept {
    switch (op) {
    case CopyOp::Copy: return source;
    case CopyOp::Or: return static_cast<ColorIndex>(destination | source);
    case CopyOp::Xor: return static_cast<ColorIndex>(destination ^ source);
    case CopyOp::AndNot: return static_cast<ColorIndex>(destination & ~source);
    }
    return source;
}
} // namespace

// Copies one row segment of `count` pixels between pixel indices. `sameRow`
// means both segments lie in one row and may overlap.
void IndexedCanvas::copyRow(std::size_t from, std::size_t to, std::size_t count,
                            CopyOp op, bool sameRow, std::vector<ColorIndex>& scratch) {
    auto* pixels = pixelData();
    if (depth_ == PixelDepth::Eight && op == CopyOp::Copy) {
        std::memmove(pixels + to, pixels + from, count);
        return;
    }
    const std::size_t perByte = depth_ == PixelDepth::Eight ? 1 :
        depth_ == PixelDepth::Four ? 2 : 8;
    const bool aligned = (from % perByte) == (to % perByte);
    const bool disjoint = !sameRow || from + count <= to || to + count <= from;
    // A plain copy that moves toward lower indexes is safe to run forward even when the ranges overlap
    // (horizontal scrolling), so the byte-wise memmove below handles it.
    const bool forwardCopy = op == CopyOp::Copy && to <= from;
    if (aligned && (disjoint || forwardCopy)) {
        auto source = from;
        auto destination = to;
        auto remaining = count;
        while (remaining != 0 && (destination % perByte) != 0) {
            writePixel(destination, combine(op, readPixel(destination), readPixel(source)));
            ++source; ++destination; --remaining;
        }
        const auto bytes = remaining / perByte;
        if (bytes != 0) {
            auto* d = pixels + destination / perByte;
            const auto* s = pixels + source / perByte;
            if (op == CopyOp::Copy) std::memmove(d, s, bytes);
            else if (op == CopyOp::Or) for (std::size_t i = 0; i < bytes; ++i) d[i] |= s[i];
            else if (op == CopyOp::Xor) for (std::size_t i = 0; i < bytes; ++i) d[i] ^= s[i];
            else for (std::size_t i = 0; i < bytes; ++i)
                d[i] = static_cast<std::uint8_t>(d[i] & ~s[i]);
            source += bytes * perByte;
            destination += bytes * perByte;
            remaining -= bytes * perByte;
        }
        while (remaining != 0) {
            writePixel(destination, combine(op, readPixel(destination), readPixel(source)));
            ++source; ++destination; --remaining;
        }
        return;
    }
    // 4-bit rows whose source and destination differ in nibble parity: build each destination
    // byte from two source bytes. Reads stay ahead of writes, so forward overlap is safe.
    if (depth_ == PixelDepth::Four && !aligned && (disjoint || forwardCopy)) {
        auto source = from;
        auto destination = to;
        auto remaining = count;
        if ((destination & 1u) != 0) {
            writePixel(destination, combine(op, readPixel(destination), readPixel(source)));
            ++source; ++destination; --remaining;
        }
        // Destination is now even and the source odd.
        const auto bytes = remaining / 2;
        auto* d = pixels + destination / 2;
        const auto* s = pixels + source / 2;
        for (std::size_t i = 0; i < bytes; ++i) {
            const auto value = static_cast<std::uint8_t>((s[i] << 4u) | (s[i + 1] >> 4u));
            if (op == CopyOp::Copy) d[i] = value;
            else if (op == CopyOp::Or) d[i] |= value;
            else if (op == CopyOp::Xor) d[i] ^= value;
            else d[i] = static_cast<std::uint8_t>(d[i] & ~value);
        }
        source += bytes * 2;
        destination += bytes * 2;
        if (remaining & 1u)
            writePixel(destination, combine(op, readPixel(destination), readPixel(source)));
        return;
    }
    // Unaligned nibbles/bits or overlapping row: snapshot the source row first.
    scratch.resize(count);
    const auto y = static_cast<std::uint32_t>(from / width_);
    copyPixelsTo(y, static_cast<std::uint32_t>(from % width_), static_cast<std::uint32_t>(count),
                 scratch.data());
    for (std::size_t i = 0; i < count; ++i)
        writePixel(to + i, combine(op, readPixel(to + i), scratch[i]));
}

Rect IndexedCanvas::copyRect(Rect source, Point destination, CopyOp op,
                             bool fillVacated) {
    if (source.width == 0 || source.height == 0 || width_ == 0 || height_ == 0) return {};
    const std::int64_t sx = source.x, sy = source.y;
    const std::int64_t dx = destination.x, dy = destination.y;
    // Offsets inside the rectangle for which both source and destination exist.
    const auto first = [](std::int64_t a, std::int64_t b) {
        return std::max<std::int64_t>({0, -a, -b});
    };
    const auto last = [](std::int64_t a, std::int64_t b, std::int64_t extent,
                         std::int64_t size) {
        return std::min<std::int64_t>({extent, size - a, size - b});
    };
    const auto i0 = first(sx, dx), i1 = last(sx, dx, source.width, width_);
    const auto j0 = first(sy, dy), j1 = last(sy, dy, source.height, height_);
    Rect changed{};
    const auto unite = [&](std::int64_t x, std::int64_t y, std::int64_t w, std::int64_t h) {
        if (w <= 0 || h <= 0) return;
        if (changed.width == 0) {
            changed = {static_cast<std::int32_t>(x), static_cast<std::int32_t>(y),
                       static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)};
            return;
        }
        const auto left = std::min<std::int64_t>(changed.x, x);
        const auto top = std::min<std::int64_t>(changed.y, y);
        const auto right = std::max<std::int64_t>(changed.x + changed.width, x + w);
        const auto bottom = std::max<std::int64_t>(changed.y + changed.height, y + h);
        changed = {static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
                   static_cast<std::uint32_t>(right - left),
                   static_cast<std::uint32_t>(bottom - top)};
    };
    const bool moved = dx != sx || dy != sy;
    if (i1 > i0 && j1 > j0 && (moved || op != CopyOp::Copy)) {
        const auto count = static_cast<std::size_t>(i1 - i0);
        std::vector<ColorIndex> scratch;
        const bool bottomUp = dy > sy;
        for (std::int64_t n = 0; n < j1 - j0; ++n) {
            const auto j = bottomUp ? j1 - 1 - n : j0 + n;
            const auto from = static_cast<std::size_t>(sy + j) * width_ +
                              static_cast<std::size_t>(sx + i0);
            const auto to = static_cast<std::size_t>(dy + j) * width_ +
                            static_cast<std::size_t>(dx + i0);
            copyRow(from, to, count, op, dy == sy, scratch);
        }
        unite(dx + i0, dy + j0, i1 - i0, j1 - j0);
    }
    if (fillVacated && moved && std::min<std::int64_t>(width_, sx + source.width) > std::max<std::int64_t>(0, sx) &&
        std::min<std::int64_t>(height_, sy + source.height) > std::max<std::int64_t>(0, sy)) {
        // Source pixels (clipped to the canvas) outside the destination rectangle.
        const auto left = std::max<std::int64_t>(0, sx);
        const auto top = std::max<std::int64_t>(0, sy);
        const auto right = std::min<std::int64_t>(width_, sx + source.width);
        const auto bottom = std::min<std::int64_t>(height_, sy + source.height);
        for (auto y = top; y < bottom; ++y) {
            const auto row = static_cast<std::size_t>(y) * width_;
            const bool inside = y >= dy && y < dy + source.height;
            const auto holeLeft = inside ? std::clamp<std::int64_t>(dx, left, right) : right;
            const auto holeRight = inside ? std::clamp<std::int64_t>(dx + source.width, left, right) : right;
            fillSpan(row + static_cast<std::size_t>(left),
                     static_cast<std::size_t>(holeLeft - left), paper_);
            fillSpan(row + static_cast<std::size_t>(holeRight),
                     static_cast<std::size_t>(right - holeRight), paper_);
        }
        unite(left, top, right - left, bottom - top);
    }
    return changed;
}

void IndexedCanvas::setPixel(std::int32_t x, std::int32_t y, ColorIndex color) {
    if (color >= paletteSize()) throw std::out_of_range("pixel index exceeds window palette");
    if (x < 0 || y < 0 || static_cast<std::uint32_t>(x) >= width_ ||
        static_cast<std::uint32_t>(y) >= height_) return;
    if (rasterOps_ && rasterOps_->setPixel(bufferView(), x, y, color)) return;
    writePixel(static_cast<std::size_t>(y) * width_ + static_cast<std::uint32_t>(x), color);
}

void IndexedCanvas::plotPixel(std::int32_t x, std::int32_t y) {
    if (x < 0 || y < 0 || static_cast<std::uint32_t>(x) >= width_ ||
        static_cast<std::uint32_t>(y) >= height_) return;
    if (rasterOps_ && rasterOps_->plotPixel(bufferView(), x, y)) return;
    const auto index = static_cast<std::size_t>(y) * width_ +
                       static_cast<std::uint32_t>(x);
    switch (overMode_) {
    case OverMode::Set:
        writePixel(index, ink_);
        break;
    case OverMode::Clear:
        writePixel(index, paper_);
        break;
    case OverMode::Invert:
        writePixel(index, static_cast<ColorIndex>((readPixel(index) ^ ink_) &
                                                   colorMask(depth_)));
        break;
    }
}

ColorIndex IndexedCanvas::pixel(std::uint32_t x, std::uint32_t y) const {
    if (x >= width_ || y >= height_) throw std::out_of_range("canvas pixel is outside bounds");
    return readPixel(static_cast<std::size_t>(y) * width_ + x);
}

void IndexedCanvas::line(Point from, Point to) {
    if (rasterOps_ && rasterOps_->line(bufferView(), from, to)) return;
    long double x0 = from.x;
    long double y0 = from.y;
    const long double clipDx = static_cast<long double>(to.x) - x0;
    const long double clipDy = static_cast<long double>(to.y) - y0;
    long double first = 0;
    long double last = 1;
    const auto clipTest = [&](long double p, long double q) {
        if (p == 0) return q >= 0;
        const long double ratio = q / p;
        if (p < 0) {
            if (ratio > last) return false;
            first = std::max(first, ratio);
        } else {
            if (ratio < first) return false;
            last = std::min(last, ratio);
        }
        return true;
    };
    if (!clipTest(-clipDx, x0) ||
        !clipTest(clipDx, static_cast<long double>(width_ - 1) - x0) ||
        !clipTest(-clipDy, y0) ||
        !clipTest(clipDy, static_cast<long double>(height_ - 1) - y0)) return;
    const auto endX = static_cast<std::int64_t>(std::llround(x0 + last * clipDx));
    const auto endY = static_cast<std::int64_t>(std::llround(y0 + last * clipDy));
    std::int64_t x = static_cast<std::int64_t>(std::llround(x0 + first * clipDx));
    std::int64_t y = static_cast<std::int64_t>(std::llround(y0 + first * clipDy));
    const std::int64_t dx = std::llabs(endX - x);
    const std::int64_t sx = x < endX ? 1 : -1;
    const std::int64_t dy = -std::llabs(endY - y);
    const std::int64_t sy = y < endY ? 1 : -1;
    std::int64_t error = dx + dy;
    for (;;) {
        plotPixel(static_cast<std::int32_t>(x), static_cast<std::int32_t>(y));
        if (x == endX && y == endY) break;
        const std::int64_t twiceError = error * 2;
        if (twiceError >= dy) { error += dy; x += sx; }
        if (twiceError <= dx) { error += dx; y += sy; }
    }
}

void IndexedCanvas::rectangle(Point topLeft, std::int32_t width, std::int32_t height,
                              bool filled) {
    if (width <= 0 || height <= 0)
        throw std::invalid_argument("rectangle dimensions must be positive");
    const auto right = static_cast<std::int64_t>(topLeft.x) + width - 1;
    const auto bottom = static_cast<std::int64_t>(topLeft.y) + height - 1;
    if (right > std::numeric_limits<std::int32_t>::max() ||
        bottom > std::numeric_limits<std::int32_t>::max())
        throw std::out_of_range("rectangle exceeds supported coordinates");
    if (filled) {
        if (rasterOps_ && rasterOps_->fillRectangle(bufferView(), topLeft,
                                                     width, height)) return;
        const auto left = std::max<std::int64_t>(0, topLeft.x);
        const auto clippedRight = std::min<std::int64_t>(width_ - 1, right);
        const auto top = std::max<std::int64_t>(0, topLeft.y);
        const auto clippedBottom = std::min<std::int64_t>(height_ - 1, bottom);
        if (left > clippedRight || top > clippedBottom) return;
        for (auto y = top; y <= clippedBottom; ++y) {
            const auto firstPixel = static_cast<std::size_t>(y) * width_ +
                                    static_cast<std::size_t>(left);
            plotSpan(firstPixel, static_cast<std::size_t>(clippedRight - left + 1));
        }
        return;
    }
    line(topLeft, {static_cast<std::int32_t>(right), topLeft.y});
    line({static_cast<std::int32_t>(right), topLeft.y},
         {static_cast<std::int32_t>(right), static_cast<std::int32_t>(bottom)});
    line({static_cast<std::int32_t>(right), static_cast<std::int32_t>(bottom)},
         {topLeft.x, static_cast<std::int32_t>(bottom)});
    line({topLeft.x, static_cast<std::int32_t>(bottom)}, topLeft);
}

void IndexedCanvas::circle(Point center, std::int32_t radius, bool filled) {
    if (radius < 0) throw std::invalid_argument("circle radius must be nonnegative");
    if (rasterOps_ && rasterOps_->circle(bufferView(), center, radius, filled)) return;
    if (filled) {
        const auto top = std::max<std::int64_t>(0,
            static_cast<std::int64_t>(center.y) - radius);
        const auto bottom = std::min<std::int64_t>(height_ - 1,
            static_cast<std::int64_t>(center.y) + radius);
        const auto radiusSquared = static_cast<std::int64_t>(radius) * radius;
        for (auto y = top; y <= bottom; ++y) {
            const auto dy = y - center.y;
            const auto remaining = radiusSquared - dy * dy;
            if (remaining < 0) continue;
            auto span = static_cast<std::int64_t>(std::sqrt(
                static_cast<long double>(remaining)));
            while ((span + 1) * (span + 1) <= remaining) ++span;
            while (span * span > remaining) --span;
            const auto left = std::max<std::int64_t>(0,
                static_cast<std::int64_t>(center.x) - span);
            const auto right = std::min<std::int64_t>(width_ - 1,
                static_cast<std::int64_t>(center.x) + span);
            if (left <= right) {
                const auto firstPixel = static_cast<std::size_t>(y) * width_ +
                                        static_cast<std::size_t>(left);
                plotSpan(firstPixel, static_cast<std::size_t>(right - left + 1));
            }
        }
        return;
    }
    std::int64_t x = radius;
    std::int64_t y = 0;
    std::int64_t error = 1 - x;
    while (x >= y) {
        const std::int64_t points[8][2] = {
            {center.x + x, center.y + y}, {center.x + y, center.y + x},
            {center.x - y, center.y + x}, {center.x - x, center.y + y},
            {center.x - x, center.y - y}, {center.x - y, center.y - x},
            {center.x + y, center.y - x}, {center.x + x, center.y - y}
        };
        for (const auto& point : points)
            if (point[0] >= 0 && point[1] >= 0 &&
                point[0] < width_ && point[1] < height_)
                plotPixel(static_cast<std::int32_t>(point[0]),
                          static_cast<std::int32_t>(point[1]));
        ++y;
        if (error < 0) error += 2 * y + 1;
        else { --x; error += 2 * (y - x + 1); }
    }
}

Rect IndexedCanvas::text(Point topLeft, const std::string& value) {
    return renderText(topLeft, value, false, true, nullptr, FontStyle::Normal);
}

Rect IndexedCanvas::text(Point topLeft, const std::string& value,
                         const BitmapFont& font, FontStyle style) {
    return renderText(topLeft, value, false, true, &font, style);
}

Rect IndexedCanvas::printText(Point topLeft, const std::string& value) {
    return renderText(topLeft, value, true, false, nullptr, FontStyle::Normal);
}

Rect IndexedCanvas::printText(Point topLeft, const std::string& value,
                              const BitmapFont& font, FontStyle style) {
    return renderText(topLeft, value, true, false, &font, style);
}

Rect IndexedCanvas::renderText(Point topLeft, const std::string& value,
                               bool fillBackground, bool useOverMode,
                               const BitmapFont* font, FontStyle style) {
    std::int64_t originX = topLeft.x;
    std::int64_t x = originX;
    std::int64_t y = topLeft.y;
    const auto cellWidth = font ? font->metrics().maxAdvance : 6;
    const auto cellHeight = font ? font->metrics().lineHeight : 8;
    const auto styleBits = fontStyleBits(style);
    const bool bold = (styleBits & fontStyleBits(FontStyle::Bold)) != 0;
    const bool underline = (styleBits & fontStyleBits(FontStyle::Underline)) != 0;
    bool hasDirty = false;
    std::int64_t dirtyLeft = 0;
    std::int64_t dirtyTop = 0;
    std::int64_t dirtyRight = 0;
    std::int64_t dirtyBottom = 0;
    const auto includePixel = [&](std::int64_t px, std::int64_t py) {
        if (!hasDirty) {
            dirtyLeft = px;
            dirtyTop = py;
            dirtyRight = px + 1;
            dirtyBottom = py + 1;
            hasDirty = true;
        } else {
            dirtyLeft = std::min(dirtyLeft, px);
            dirtyTop = std::min(dirtyTop, py);
            dirtyRight = std::max(dirtyRight, px + 1);
            dirtyBottom = std::max(dirtyBottom, py + 1);
        }
    };
    for (std::size_t offset = 0; offset < value.size();) {
        const auto raw = static_cast<std::uint8_t>(value[offset]);
        if (raw == '\n') {
            x = originX;
            y += cellHeight;
            ++offset;
            continue;
        }
        if (raw == '\r') {
            ++offset;
            continue;
        }
        const auto character = font ? nextAsciiCharacter(value, offset) :
            static_cast<std::uint8_t>(raw < 128 ? value[offset++] : '?');
        const auto pattern = font ? std::array<std::uint8_t, 5>{} : glyph(
            static_cast<char>(character));
        FontGlyph bitmapGlyph{};
        if (font) font->readGlyph(character, bitmapGlyph);
        const auto glyphLeft = font ? static_cast<std::int64_t>(bitmapGlyph.xOffset) : 0;
        const auto glyphTop = font ? static_cast<std::int64_t>(font->metrics().ascent) -
            (bitmapGlyph.yOffset + bitmapGlyph.height) : 0;
        const auto glyphWidth = font ? bitmapGlyph.width : 5;
        const auto glyphHeight = font ? bitmapGlyph.height : 7;
        const auto advance = font ? bitmapGlyph.advance : 6;
        const auto underlineY = font ? std::min<std::int64_t>(cellHeight - 1,
            font->metrics().ascent + 1) : 6;
        // The default PRINT font uses 6x8 cells and most QL/32 windows use
        // packed 4-bit pixels. Write three complete packed bytes per glyph
        // row instead of testing and read/modify/writing all 48 cell pixels.
        if (!font && fillBackground && !useOverMode && depth_ == PixelDepth::Four &&
            (width_ & 1u) == 0 && x >= 0 && (x & 1) == 0 && y >= 0 &&
            x + 6 <= width_ && y + 8 <= height_) {
            auto* pixels = pixelData();
            const auto packedRow = static_cast<std::size_t>(y) * width_ +
                                   static_cast<std::size_t>(x);
            for (std::int64_t row = 0; row < 8; ++row) {
                const auto rowIndex = packedRow + static_cast<std::size_t>(row) * width_;
                for (std::int64_t pair = 0; pair < 3; ++pair) {
                    const auto firstColumn = pair * 2;
                    const auto colorAt = [&](std::int64_t column) {
                        return column < 5 && row < 7 &&
                            (pattern[static_cast<std::size_t>(column)] &
                             (1u << static_cast<unsigned>(row))) != 0 ? ink_ : paper_;
                    };
                    pixels[(rowIndex + static_cast<std::size_t>(firstColumn)) / 2] =
                        static_cast<std::uint8_t>((colorAt(firstColumn) << 4u) |
                                                  colorAt(firstColumn + 1));
                }
            }
            const auto left = static_cast<std::int64_t>(x);
            const auto top = static_cast<std::int64_t>(y);
            if (!hasDirty) {
                dirtyLeft = left;
                dirtyTop = top;
                dirtyRight = left + 6;
                dirtyBottom = top + 8;
                hasDirty = true;
            } else {
                dirtyLeft = std::min(dirtyLeft, left);
                dirtyTop = std::min(dirtyTop, top);
                dirtyRight = std::max(dirtyRight, left + 6);
                dirtyBottom = std::max(dirtyBottom, top + 8);
            }
            x += advance;
            continue;
        }
        const auto left = std::min<std::int64_t>(fillBackground ? 0 : glyphLeft,
                                                 glyphLeft);
        const auto top = std::min<std::int64_t>(fillBackground ? 0 : glyphTop,
                                                glyphTop);
        auto right = std::max<std::int64_t>(fillBackground ? cellWidth : 0,
            glyphLeft + glyphWidth + (bold ? 1 : 0));
        auto bottom = std::max<std::int64_t>(fillBackground ? cellHeight : 0,
            glyphTop + glyphHeight);
        if (underline) {
            right = std::max<std::int64_t>(right, advance);
            bottom = std::max<std::int64_t>(bottom, underlineY + 1);
        }
        for (std::int64_t row = top; row < bottom; ++row) {
            for (std::int64_t column = left; column < right; ++column) {
                const auto px = x + column;
                const auto py = y + row;
                if (px < 0 || py < 0 || px >= width_ || py >= height_) continue;
                const auto glyphPixel = [&](std::int64_t pixelX) {
                    if (font) {
                        if (pixelX < glyphLeft || pixelX >= glyphLeft + bitmapGlyph.width ||
                            row < glyphTop || row >= glyphTop + bitmapGlyph.height)
                            return false;
                        return bitmapGlyph.pixel(
                            static_cast<std::uint8_t>(pixelX - glyphLeft),
                            static_cast<std::uint8_t>(row - glyphTop));
                    }
                    return pixelX >= 0 && pixelX < 5 && row >= 0 && row < 7 &&
                        (pattern[static_cast<std::size_t>(pixelX)] &
                         (1u << static_cast<unsigned>(row))) != 0;
                };
                const bool glyphInk = glyphPixel(column) ||
                    (bold && glyphPixel(column - 1));
                const bool set = glyphInk || (underline && row == underlineY &&
                                               column >= 0 && column < advance);
                if (!set && fillBackground && column >= 0 && column < cellWidth &&
                    row >= 0 && row < cellHeight) {
                    writePixel(static_cast<std::size_t>(py) * width_ +
                               static_cast<std::size_t>(px), paper_);
                    includePixel(px, py);
                } else if (set && useOverMode) {
                    plotPixel(static_cast<std::int32_t>(px),
                              static_cast<std::int32_t>(py));
                    includePixel(px, py);
                } else if (set) {
                    writePixel(static_cast<std::size_t>(py) * width_ +
                               static_cast<std::size_t>(px), ink_);
                    includePixel(px, py);
                }
            }
        }
        x += advance;
    }
    if (!hasDirty) return {};
    return {static_cast<std::int32_t>(dirtyLeft),
            static_cast<std::int32_t>(dirtyTop),
            static_cast<std::uint32_t>(dirtyRight - dirtyLeft),
            static_cast<std::uint32_t>(dirtyBottom - dirtyTop)};
}

void IndexedCanvas::resize(std::uint32_t width, std::uint32_t height) {
    if (width > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()) ||
        height > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()))
        throw std::out_of_range("canvas dimensions exceed supported coordinates");
    if (width == width_ && height == height_) return;

    const auto newBytes = checkedCanvasBytes(width, height, depth_);
    const auto oldBytes = storageBytes();
    const bool inPlace = arena_ ? newBytes <= arena_->capacity(arenaHandle_)
                                : newBytes <= pixels_.capacity();
    if (inPlace) {
        const auto oldWidth = width_;
        const auto oldHeight = height_;
        const auto copyWidth = std::min(oldWidth, width);
        const auto copyHeight = std::min(oldHeight, height);
        if (arena_) {
            if (newBytes > oldBytes) {
                arena_->resizeInPlace(arenaHandle_, newBytes);
                arenaPixels_ = arena_->data(arenaHandle_);
            }
        } else if (newBytes > pixels_.size()) {
            pixels_.resize(newBytes, 0);
        }

        // Move overlapping rows in the safe direction when the row stride
        // changes. This reuses the existing allocation instead of requiring a
        // second full-size buffer.
        if (width > oldWidth) {
            for (std::uint32_t row = copyHeight; row > 0; --row)
                for (std::uint32_t column = copyWidth; column > 0; --column) {
                    const auto source = static_cast<std::size_t>(row - 1) * oldWidth + column - 1;
                    const auto destination = static_cast<std::size_t>(row - 1) * width + column - 1;
                    writePixel(destination, readPixel(source));
                }
        } else {
            for (std::uint32_t row = 0; row < copyHeight; ++row)
                for (std::uint32_t column = 0; column < copyWidth; ++column) {
                    const auto source = static_cast<std::size_t>(row) * oldWidth + column;
                    const auto destination = static_cast<std::size_t>(row) * width + column;
                    writePixel(destination, readPixel(source));
                }
        }

        width_ = width;
        height_ = height;
        for (std::uint32_t row = 0; row < height; ++row)
            for (std::uint32_t column = 0; column < width; ++column)
                if (row >= copyHeight || column >= copyWidth)
                    writePixel(static_cast<std::size_t>(row) * width + column, paper_);
        if (arena_) {
            if (newBytes < oldBytes) {
                arena_->resizeInPlace(arenaHandle_, newBytes);
                arena_->trim(arenaHandle_);
                arenaPixels_ = arena_->data(arenaHandle_);
            }
        } else if (newBytes < pixels_.size()) {
            pixels_.resize(newBytes);
        }
        return;
    }

    // Growth when the largest free block cannot hold a second copy: free the
    // old pixels first and start from a cleared (paper) canvas. QL/32-specific.
    if (arena_ && arena_->lowMemoryFor(newBytes)) {
        arena_->reportResize(CanvasResizePhase::BeforeAllocation, oldBytes, newBytes);
        arena_->reallocateDiscard(arenaHandle_, newBytes);
        arenaPixels_ = arena_->data(arenaHandle_);
        width_ = width;
        height_ = height;
        clear();
        arena_->reportResize(CanvasResizePhase::AfterSwap, oldBytes, newBytes);
        return;
    }

    if (arena_)
        arena_->reportResize(CanvasResizePhase::BeforeAllocation, oldBytes, newBytes);
    IndexedCanvas resized(width, height, depth_);
    resized.setInk(ink_);
    resized.setPaper(paper_);
    resized.setOverMode(overMode_);
    resized.clear();
    const auto copyWidth = std::min(width_, width);
    const auto copyHeight = std::min(height_, height);
    for (std::uint32_t row = 0; row < copyHeight; ++row)
        for (std::uint32_t column = 0; column < copyWidth; ++column) {
            const auto color = readPixel(static_cast<std::size_t>(row) * width_ + column);
            resized.writePixel(static_cast<std::size_t>(row) * width + column, color);
        }
    if (arena_) {
        arena_->reportResize(CanvasResizePhase::BothBuffersLive,
                             oldBytes, newBytes);
        arena_->replace(arenaHandle_, std::move(resized.pixels_));
        arenaPixels_ = arena_->data(arenaHandle_);
        arena_->reportResize(CanvasResizePhase::AfterSwap,
                             oldBytes, newBytes);
    } else {
        pixels_.swap(resized.pixels_);
    }
    width_ = width;
    height_ = height;
}

WindowManager::WindowManager(std::uint32_t screenWidth, std::uint32_t screenHeight,
                             std::shared_ptr<const CanvasRasterOps> rasterOps)
    : screenWidth_(screenWidth), screenHeight_(screenHeight),
      arena_(), rasterOps_(std::move(rasterOps)) {
    if (screenWidth_ == 0 || screenHeight_ == 0)
        throw std::invalid_argument("window manager screen dimensions must be positive");
    if (screenWidth_ > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()) ||
        screenHeight_ > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()))
        throw std::out_of_range("window manager screen exceeds supported coordinates");
}

void WindowManager::validate(Rect bounds) {
    if (bounds.width == 0 || bounds.height == 0)
        throw std::invalid_argument("window dimensions must be positive");
    const auto right = static_cast<std::int64_t>(bounds.x) + bounds.width;
    const auto bottom = static_cast<std::int64_t>(bounds.y) + bounds.height;
    if (right > std::numeric_limits<std::int32_t>::max() ||
        bottom > std::numeric_limits<std::int32_t>::max())
        throw std::out_of_range("window bounds exceed supported coordinates");
}

WindowId WindowManager::create(SessionId owner, Rect bounds, PixelDepth depth) {
    if (owner == 0) throw std::invalid_argument("window owner must be a valid session");
    validate(bounds);
    const auto viewport = taskViewport(owner);
    const auto screenX = static_cast<std::int64_t>(viewport.originX) +
                         viewport.offsetX + bounds.x;
    const auto screenY = static_cast<std::int64_t>(viewport.originY) +
                         viewport.offsetY + bounds.y;
    if (screenX < std::numeric_limits<std::int32_t>::min() ||
        screenY < std::numeric_limits<std::int32_t>::min() ||
        screenX + bounds.width > std::numeric_limits<std::int32_t>::max() ||
        screenY + bounds.height > std::numeric_limits<std::int32_t>::max())
        throw std::out_of_range("window bounds exceed supported screen coordinates");
    (void)checkedCanvasBytes(bounds.width, bounds.height, depth);
    if (nextId_ == 0) throw std::overflow_error("window identifiers exhausted");
    const WindowId id = nextId_++;
    windows_.push_back({id, owner, bounds, true,
                        IndexedCanvas(bounds.width, bounds.height, depth,
                                      &arena_, rasterOps_.get())});
    return id;
}

WindowManager::Entry& WindowManager::find(WindowId id) {
    const auto found = std::find_if(windows_.begin(), windows_.end(),
                                    [id](const Entry& item) { return item.id == id; });
    if (found == windows_.end()) throw std::out_of_range("unknown window identifier");
    return *found;
}

const WindowManager::Entry& WindowManager::find(WindowId id) const {
    const auto found = std::find_if(windows_.begin(), windows_.end(),
                                    [id](const Entry& item) { return item.id == id; });
    if (found == windows_.end()) throw std::out_of_range("unknown window identifier");
    return *found;
}

void WindowManager::close(WindowId id) {
    const auto found = std::find_if(windows_.begin(), windows_.end(),
                                    [id](const Entry& item) { return item.id == id; });
    if (found == windows_.end()) throw std::out_of_range("unknown window identifier");
    windows_.erase(found);
}

void WindowManager::closeSession(SessionId owner) {
    windows_.remove_if([owner](const Entry& item) { return item.owner == owner; });
    taskViewports_.erase(owner);
}

WindowState WindowManager::windowState(WindowId id) const {
    const auto& entry = find(id);
    const auto bounds = screenBounds(entry);
    return {entry.id, entry.owner, bounds, clipToTask(entry, bounds),
            entry.canvas.depth(), entry.visible};
}

std::optional<HitTarget> WindowManager::hitTest(Point point) const {
    for (auto entry = windows_.rbegin(); entry != windows_.rend(); ++entry) {
        if (!entry->visible) continue;
        const Rect bounds = screenBounds(*entry);
        const Rect clip = clipToTask(*entry, bounds);
        const auto right = static_cast<std::int64_t>(clip.x) + clip.width;
        const auto bottom = static_cast<std::int64_t>(clip.y) + clip.height;
        if (clip.width == 0 || clip.height == 0 || point.x < clip.x || point.y < clip.y ||
            static_cast<std::int64_t>(point.x) >= right ||
            static_cast<std::int64_t>(point.y) >= bottom)
            continue;
        return HitTarget{entry->id, entry->owner,
            {static_cast<std::int32_t>(point.x - bounds.x),
             static_cast<std::int32_t>(point.y - bounds.y)}};
    }
    return std::nullopt;
}

void WindowManager::setTaskViewport(SessionId owner, TaskViewport viewport) {
    if (owner == 0) throw std::invalid_argument("task viewport owner must be valid");
    validate(viewport);
    for (const auto& entry : windows_) {
        if (entry.owner != owner) continue;
        const auto x = static_cast<std::int64_t>(viewport.originX) +
                       viewport.offsetX + entry.bounds.x;
        const auto y = static_cast<std::int64_t>(viewport.originY) +
                       viewport.offsetY + entry.bounds.y;
        const auto right = x + entry.bounds.width;
        const auto bottom = y + entry.bounds.height;
        if (x < std::numeric_limits<std::int32_t>::min() ||
            y < std::numeric_limits<std::int32_t>::min() ||
            right > std::numeric_limits<std::int32_t>::max() ||
            bottom > std::numeric_limits<std::int32_t>::max())
            throw std::out_of_range("task viewport places a window outside supported coordinates");
    }
    taskViewports_[owner] = viewport;
}

TaskViewport WindowManager::taskViewport(SessionId owner) const {
    const auto found = taskViewports_.find(owner);
    if (found != taskViewports_.end()) return found->second;
    return {0, 0, screenWidth_, screenHeight_};
}

void WindowManager::releaseTaskViewportIfUnused(SessionId owner) {
    const auto remains = std::find_if(windows_.begin(), windows_.end(),
        [owner](const Entry& entry) { return entry.owner == owner; });
    if (remains == windows_.end()) taskViewports_.erase(owner);
}

void WindowManager::setBounds(WindowId id, Rect bounds) {
    validate(bounds);
    auto& entry = find(id);
    const auto viewport = taskViewport(entry.owner);
    const auto x = static_cast<std::int64_t>(viewport.originX) +
                   viewport.offsetX + bounds.x;
    const auto y = static_cast<std::int64_t>(viewport.originY) +
                   viewport.offsetY + bounds.y;
    if (x < std::numeric_limits<std::int32_t>::min() ||
        y < std::numeric_limits<std::int32_t>::min() ||
        x + bounds.width > std::numeric_limits<std::int32_t>::max() ||
        y + bounds.height > std::numeric_limits<std::int32_t>::max())
        throw std::out_of_range("window bounds exceed supported screen coordinates");
    (void)checkedCanvasBytes(bounds.width, bounds.height, entry.canvas.depth());
    if (bounds.width == entry.bounds.width && bounds.height == entry.bounds.height) {
        entry.bounds = bounds;
        return;
    }
    entry.canvas.resize(bounds.width, bounds.height);
    entry.bounds = bounds;
}

void WindowManager::setPixelDepth(WindowId id, PixelDepth depth) {
    auto& entry = find(id);
    (void)checkedCanvasBytes(entry.bounds.width, entry.bounds.height, depth);
    entry.canvas.setDepth(depth);
}

void WindowManager::setScreenSize(std::uint32_t width, std::uint32_t height) {
    (void)checkedPixelCount(width, height);
    const auto oldWidth = screenWidth_;
    const auto oldHeight = screenHeight_;
    screenWidth_ = width;
    screenHeight_ = height;
    for (auto& [owner, viewport] : taskViewports_) {
        (void)owner;
        if (viewport.originX == 0 && viewport.originY == 0 &&
            viewport.offsetX == 0 && viewport.offsetY == 0 &&
            viewport.canvasWidth == oldWidth && viewport.canvasHeight == oldHeight) {
            viewport.canvasWidth = width;
            viewport.canvasHeight = height;
        }
    }
}

void WindowManager::clearWindows() noexcept {
    windows_.clear();
}

void WindowManager::setVisible(WindowId id, bool visible) {
    find(id).visible = visible;
}

void WindowManager::raise(WindowId id) {
    const auto found = std::find_if(windows_.begin(), windows_.end(),
                                    [id](const Entry& item) { return item.id == id; });
    if (found == windows_.end()) throw std::out_of_range("unknown window identifier");
    windows_.splice(windows_.end(), windows_, found);
}

bool WindowManager::raiseSession(SessionId owner) {
    auto current = windows_.begin();
    const auto originalWindowCount = windows_.size();
    bool raised = false;
    for (std::size_t index = 0; index < originalWindowCount; ++index) {
        const auto window = current++;
        if (window->owner == owner) {
            windows_.splice(windows_.end(), windows_, window);
            raised = true;
        }
    }
    return raised;
}

void WindowManager::validate(TaskViewport viewport) {
    if (viewport.canvasWidth == 0 || viewport.canvasHeight == 0)
        throw std::invalid_argument("task canvas dimensions must be positive");
    const auto right = static_cast<std::int64_t>(viewport.originX) + viewport.canvasWidth;
    const auto bottom = static_cast<std::int64_t>(viewport.originY) + viewport.canvasHeight;
    if (right > std::numeric_limits<std::int32_t>::max() ||
        bottom > std::numeric_limits<std::int32_t>::max())
        throw std::out_of_range("task viewport exceeds supported coordinates");
}

Rect WindowManager::screenBounds(const Entry& entry) const {
    return screenBounds(entry, taskViewport(entry.owner));
}

Rect WindowManager::screenBounds(const Entry& entry,
                                 const TaskViewport& viewport) const {
    const auto x = static_cast<std::int64_t>(viewport.originX) +
                   viewport.offsetX + entry.bounds.x;
    const auto y = static_cast<std::int64_t>(viewport.originY) +
                   viewport.offsetY + entry.bounds.y;
    if (x < std::numeric_limits<std::int32_t>::min() ||
        y < std::numeric_limits<std::int32_t>::min() ||
        x + entry.bounds.width > std::numeric_limits<std::int32_t>::max() ||
        y + entry.bounds.height > std::numeric_limits<std::int32_t>::max())
        throw std::out_of_range("window bounds exceed supported screen coordinates");
    return {static_cast<std::int32_t>(x), static_cast<std::int32_t>(y),
            entry.bounds.width, entry.bounds.height};
}

Rect WindowManager::clipToTask(const Entry& entry, Rect bounds) const {
    return clipToViewport(taskViewport(entry.owner), bounds);
}

Rect WindowManager::clipToViewport(const TaskViewport& viewport, Rect bounds) const {
    const auto left = std::max<std::int64_t>({0, bounds.x, viewport.originX});
    const auto top = std::max<std::int64_t>({0, bounds.y, viewport.originY});
    const auto right = std::min<std::int64_t>({
        screenWidth_, static_cast<std::int64_t>(bounds.x) + bounds.width,
        static_cast<std::int64_t>(viewport.originX) + viewport.canvasWidth});
    const auto bottom = std::min<std::int64_t>({
        screenHeight_, static_cast<std::int64_t>(bounds.y) + bounds.height,
        static_cast<std::int64_t>(viewport.originY) + viewport.canvasHeight});
    if (left >= right || top >= bottom) return {};
    return {static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
            static_cast<std::uint32_t>(right - left),
            static_cast<std::uint32_t>(bottom - top)};
}

IndexedCanvas& WindowManager::canvas(WindowId id) { return find(id).canvas; }

const IndexedCanvas& WindowManager::canvas(WindowId id) const { return find(id).canvas; }

std::vector<ColorIndex> WindowManager::compose(ColorIndex desktopPaper) const {
    const auto framePixels = checkedPixelCount(screenWidth_, screenHeight_);
    std::vector<ColorIndex> frame;
    frame.reserve(framePixels);
    composeInto(frame, desktopPaper);
    return frame;
}

void WindowManager::composeInto(std::vector<ColorIndex>& frame,
                                ColorIndex desktopPaper) const {
    const auto framePixels = checkedPixelCount(screenWidth_, screenHeight_);
    frame.resize(framePixels);
    std::fill(frame.begin(), frame.end(), desktopPaper);
    for (const auto& entry : windows_) {
        if (!entry.visible) continue;
        const auto bounds = screenBounds(entry);
        const Rect visible = clipToTask(entry, bounds);
        if (visible.width == 0 || visible.height == 0) continue;
        const auto sourceX = static_cast<std::uint32_t>(
            static_cast<std::int64_t>(visible.x) - bounds.x);
        const auto sourceY = static_cast<std::uint32_t>(
            static_cast<std::int64_t>(visible.y) - bounds.y);
        for (std::uint32_t row = 0; row < visible.height; ++row) {
            const auto destinationOffset =
                static_cast<std::size_t>(visible.y + static_cast<std::int32_t>(row)) *
                    screenWidth_ + static_cast<std::uint32_t>(visible.x);
            entry.canvas.copyPixelsTo(sourceY + row, sourceX, visible.width,
                                      frame.data() + destinationOffset);
        }
    }
}

void WindowManager::composeRowInto(std::uint32_t y,
                                   std::vector<ColorIndex>& row,
                                   ColorIndex desktopPaper) const {
    composeRegionRowInto(y, 0, screenWidth_, row, desktopPaper);
}

void WindowManager::composeRegionRowInto(std::uint32_t y, std::uint32_t x,
                                         std::uint32_t width,
                                         std::vector<ColorIndex>& row,
                                         ColorIndex desktopPaper) const {
    if (y >= screenHeight_ || x > screenWidth_ ||
        width > screenWidth_ - x)
        throw std::out_of_range("composed region row is outside the screen");
    row.resize(width);
    std::fill(row.begin(), row.end(), desktopPaper);
    if (width == 0) return;
    const auto right = x + width;
    for (const auto& entry : windows_) {
        if (!entry.visible) continue;
        const auto viewport = taskViewport(entry.owner);
        const auto bounds = screenBounds(entry, viewport);
        const Rect visible = clipToViewport(viewport, bounds);
        if (visible.width == 0 || visible.height == 0 ||
            y < static_cast<std::uint32_t>(visible.y) ||
            y >= static_cast<std::uint32_t>(visible.y) + visible.height)
            continue;
        const auto left = std::max(x, static_cast<std::uint32_t>(visible.x));
        const auto clippedRight = std::min(right,
            static_cast<std::uint32_t>(visible.x) + visible.width);
        if (left >= clippedRight) continue;
        const auto sourceX = static_cast<std::uint32_t>(
            static_cast<std::int64_t>(left) - bounds.x);
        const auto sourceY = static_cast<std::uint32_t>(
            static_cast<std::int64_t>(y) - bounds.y);
        entry.canvas.copyPixelsTo(sourceY, sourceX,
            clippedRight - left, row.data() + (left - x));
    }
}

std::vector<WindowState> WindowManager::compositionOrder() const {
    std::vector<WindowState> result;
    result.reserve(windows_.size());
    for (const auto& entry : windows_) {
        if (!entry.visible) continue;
        const auto bounds = screenBounds(entry);
        const Rect visible = clipToTask(entry, bounds);
        if (visible.width == 0 || visible.height == 0) continue;
        result.push_back({entry.id, entry.owner, bounds, visible,
                          entry.canvas.depth(), entry.visible});
    }
    return result;
}

void WindowManager::tile() {
    std::vector<Entry*> visible;
    visible.reserve(windows_.size());
    for (auto& entry : windows_) {
        if (entry.visible) visible.push_back(&entry);
    }
    if (visible.empty()) return;

    if (visible.size() > std::numeric_limits<std::uint32_t>::max())
        throw std::runtime_error("too many visible windows to tile");
    const auto count = static_cast<std::uint32_t>(visible.size());
    if (visible.size() > static_cast<std::uint64_t>(screenWidth_) * screenHeight_)
        throw std::runtime_error("not enough screen pixels to tile all visible windows");
    auto columns = static_cast<std::uint32_t>(std::sqrt(static_cast<double>(count)));
    if (columns * columns < count) ++columns;
    columns = std::min(columns, screenWidth_);
    auto rows = (count + columns - 1) / columns;
    if (rows > screenHeight_) {
        rows = screenHeight_;
        columns = (count + rows - 1) / rows;
    }
    std::vector<Rect> tiledBounds;
    tiledBounds.reserve(visible.size());
    std::size_t requiredBytes = 0;
    for (std::size_t index = 0; index < visible.size(); ++index) {
        const auto column = static_cast<std::uint32_t>(index % columns);
        const auto row = static_cast<std::uint32_t>(index / columns);
        const auto left = static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(column) * screenWidth_ / columns);
        const auto right = static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(column + 1) * screenWidth_ / columns);
        const auto top = static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(row) * screenHeight_ / rows);
        const auto bottom = static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(row + 1) * screenHeight_ / rows);
        Rect bounds{static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
                    right - left, bottom - top};
        const auto bytes = checkedCanvasBytes(bounds.width, bounds.height,
                                               visible[index]->canvas.depth());
        if (bytes > std::numeric_limits<std::size_t>::max() - requiredBytes)
            throw std::length_error("tiled canvas size exceeds addressable memory");
        requiredBytes += bytes;
        tiledBounds.push_back(bounds);
    }
    for (const auto& entry : windows_) {
        if (entry.visible) continue;
        const auto bytes = entry.canvas.storageBytes();
        if (bytes > std::numeric_limits<std::size_t>::max() - requiredBytes)
            throw std::length_error("tiled canvas size exceeds addressable memory");
        requiredBytes += bytes;
    }
    std::vector<Rect> localBounds;
    localBounds.reserve(visible.size());
    for (std::size_t index = 0; index < visible.size(); ++index) {
        const auto viewport = taskViewport(visible[index]->owner);
        const auto localX = static_cast<std::int64_t>(tiledBounds[index].x) -
                            viewport.originX - viewport.offsetX;
        const auto localY = static_cast<std::int64_t>(tiledBounds[index].y) -
                            viewport.originY - viewport.offsetY;
        if (localX < std::numeric_limits<std::int32_t>::min() ||
            localX > std::numeric_limits<std::int32_t>::max() ||
            localY < std::numeric_limits<std::int32_t>::min() ||
            localY > std::numeric_limits<std::int32_t>::max())
            throw std::out_of_range("tiled window position exceeds supported coordinates");
        localBounds.push_back({static_cast<std::int32_t>(localX),
                               static_cast<std::int32_t>(localY),
                               tiledBounds[index].width,
                               tiledBounds[index].height});
    }
    for (std::size_t index = 0; index < visible.size(); ++index) {
        visible[index]->canvas.resize(tiledBounds[index].width, tiledBounds[index].height);
        visible[index]->bounds = localBounds[index];
    }
}

} // namespace ql32::graphics
