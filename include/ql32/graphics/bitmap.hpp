#pragma once

#include "ql32/runtime/storage.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ql32::graphics {

using BitmapHandle = std::uint32_t;

struct BitmapInfo {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

using BitmapRgb = std::array<std::uint8_t, 3>;
using BitmapPalette = std::array<BitmapRgb, 16>;

// QIMG v2 is a bounded, uncompressed, top-to-bottom indexed-4 image with an
// embedded 16-entry RGB palette. Rows are packed high-nibble-first.
class IndexedBitmap {
public:
    static constexpr std::uint8_t Version = 2;
    static constexpr std::size_t HeaderSize = 64;
    static constexpr std::uint32_t MaximumDimension = 2048;
    static constexpr std::uint32_t MaximumPayloadBytes = 1024 * 1024;
    // Images whose payload fits are read once at open and served from RAM;
    // larger ones stream rows from the open file.
    static constexpr std::uint32_t MaximumCachedBytes = 4096;

    static std::unique_ptr<IndexedBitmap> open(
        std::unique_ptr<runtime::StorageReadHandle> source);

    // RAM budgets for NEWIMAGE/NEWMASK/GGRAB per registry (session).
#if defined(ARDUINO) && !defined(BOARD_HAS_PSRAM)
    static constexpr std::size_t RamBudgetBytes = 24 * 1024;
    static constexpr std::size_t RamImageMaxBytes = 16 * 1024;
#elif defined(ARDUINO)
    static constexpr std::size_t RamBudgetBytes = 512 * 1024;
    static constexpr std::size_t RamImageMaxBytes = 256 * 1024;
#else
    static constexpr std::size_t RamBudgetBytes = 8 * 1024 * 1024;
    static constexpr std::size_t RamImageMaxBytes = 1024 * 1024;
#endif

    // Writable RAM images (4-bit, QIMG row layout) and 1-bit masks (bit 7 is
    // the leftmost pixel, rows padded to whole bytes).
    static std::unique_ptr<IndexedBitmap> createRam(std::uint32_t width, std::uint32_t height,
                                                    const BitmapPalette& palette,
                                                    std::uint8_t fill);
    static std::unique_ptr<IndexedBitmap> createMask(std::uint32_t width, std::uint32_t height);
    static std::size_t ramBytesFor(std::uint32_t width, std::uint32_t height, bool mask) noexcept {
        return static_cast<std::size_t>(mask ? (width + 7u) / 8u : (width + 1u) / 2u) * height;
    }
    bool isMask() const noexcept { return mask_; }
    bool isRam() const noexcept { return ram_; }
    std::size_t ramBytes() const noexcept { return ram_ ? cache_.size() : 0; }
    // Palette index (or mask bit), -1 outside the image.
    int pixel(std::int64_t x, std::int64_t y) const noexcept;
    void setPixel(std::uint32_t x, std::uint32_t y, std::uint8_t value) noexcept;

    BitmapInfo info() const noexcept { return {width_, height_}; }
    const BitmapPalette& palette() const noexcept { return palette_; }
    bool readRow(std::uint32_t row, std::vector<std::uint8_t>& pixels) const;
    std::uint32_t stride() const noexcept { return stride_; }
    bool cached() const noexcept { return !cache_.empty(); }
    // Packed rows (high nibble first) [first, first+count). Cached images
    // return a pointer into the cache; streamed ones fill `scratch`.
    const std::uint8_t* packedRows(std::uint32_t first, std::uint32_t count,
                                   std::vector<std::uint8_t>& scratch) const;

private:
    IndexedBitmap(std::unique_ptr<runtime::StorageReadHandle> source,
                  std::uint32_t width, std::uint32_t height,
                  std::uint32_t stride, BitmapPalette palette);

    std::unique_ptr<runtime::StorageReadHandle> source_;
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    std::uint32_t stride_ = 0;
    BitmapPalette palette_{};
    std::vector<std::uint8_t> cache_;
    bool ram_ = false;
    bool mask_ = false;
};

// A registry belongs to one BASIC Interpreter, so loaded image handles and
// their open storage readers are automatically session-owned.
class BitmapRegistry {
public:
    explicit BitmapRegistry(std::shared_ptr<runtime::StorageService> storage = {});
    BitmapRegistry(const BitmapRegistry&) = delete;
    BitmapRegistry& operator=(const BitmapRegistry&) = delete;

    BitmapHandle load(const std::string& path);
    // Registers a RAM image or mask; throws std::invalid_argument when the
    // per-image or per-session RAM budget would be exceeded.
    BitmapHandle add(std::unique_ptr<IndexedBitmap> bitmap);
    IndexedBitmap& mutableGet(BitmapHandle handle);
    // Loads a QIMG file as a 1-bit mask (index 0 -> 0, any other index -> 1).
    BitmapHandle loadMask(const std::string& path);
    // Writes a QIMG v2 file; refuses to replace an existing file unless `force`.
    void save(BitmapHandle handle, const std::string& path, bool force);
    // Streams a QIMG v2 file from a row callback, with no image held in RAM.
    using RowSource = std::function<void(std::uint32_t y, std::vector<std::uint8_t>& row)>;
    void saveRows(const std::string& path, bool force, std::uint32_t width, std::uint32_t height,
                  const BitmapPalette& palette, const RowSource& rows);
    std::size_t ramUsed() const noexcept { return ramUsed_; }
    void unload(BitmapHandle handle);
    const IndexedBitmap& get(BitmapHandle handle) const;

private:
    std::shared_ptr<runtime::StorageService> storage_;
    std::map<BitmapHandle, std::unique_ptr<IndexedBitmap>> loaded_;
    BitmapHandle nextHandle_ = 1;
    std::size_t ramUsed_ = 0;
};

} // namespace ql32::graphics
