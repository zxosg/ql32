#include "ql32/graphics/bitmap.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <utility>

namespace ql32::graphics {
namespace {

std::uint16_t little16(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint16_t>(bytes[0]) |
        static_cast<std::uint16_t>(bytes[1] << 8);
}

std::uint32_t little32(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint32_t>(bytes[0]) |
        (static_cast<std::uint32_t>(bytes[1]) << 8) |
        (static_cast<std::uint32_t>(bytes[2]) << 16) |
        (static_cast<std::uint32_t>(bytes[3]) << 24);
}

} // namespace

IndexedBitmap::IndexedBitmap(
        std::unique_ptr<runtime::StorageReadHandle> source,
        std::uint32_t width, std::uint32_t height, std::uint32_t stride,
        BitmapPalette palette)
    : source_(std::move(source)), width_(width), height_(height), stride_(stride),
      palette_(std::move(palette)) {}

std::unique_ptr<IndexedBitmap> IndexedBitmap::open(
        std::unique_ptr<runtime::StorageReadHandle> source) {
    if (!source || source->size() < HeaderSize ||
        source->size() > HeaderSize + MaximumPayloadBytes)
        throw std::invalid_argument("QIMG file size is outside supported bounds");

    std::array<std::uint8_t, HeaderSize> header{};
    if (source->readAt(0, header.data(), header.size()) != header.size())
        throw std::invalid_argument("QIMG header is truncated");
    if (header[0] != 'Q' || header[1] != 'I' || header[2] != 'M' || header[3] != 'G' ||
        header[4] != Version || header[5] != 4)
        throw std::invalid_argument("invalid QIMG header or pixel format");

    const auto width = little16(header.data() + 6);
    const auto height = little16(header.data() + 8);
    const auto stride = little16(header.data() + 10);
    const auto payloadSize = little32(header.data() + 12);
    BitmapPalette palette{};
    for (std::size_t index = 0; index < palette.size(); ++index) {
        const auto offset = 16 + index * 3;
        palette[index] = {header[offset], header[offset + 1], header[offset + 2]};
    }
    if (width == 0 || height == 0 || width > MaximumDimension ||
        height > MaximumDimension)
        throw std::invalid_argument("QIMG dimensions are outside supported bounds");
    const auto expectedStride = (static_cast<std::uint32_t>(width) + 1u) / 2u;
    const auto expectedPayload = static_cast<std::uint64_t>(expectedStride) * height;
    if (stride != expectedStride || payloadSize != expectedPayload ||
        payloadSize > MaximumPayloadBytes ||
        source->size() != HeaderSize + expectedPayload)
        throw std::invalid_argument("QIMG stride or payload size is invalid");

    std::vector<std::uint8_t> cache;
    if (payloadSize <= MaximumCachedBytes) {
        cache.resize(payloadSize);
        if (source->readAt(HeaderSize, cache.data(), cache.size()) != cache.size())
            throw std::invalid_argument("QIMG pixel data is truncated");
        source.reset();
    }
    std::unique_ptr<IndexedBitmap> bitmap(
        new IndexedBitmap(std::move(source), width, height, stride,
                          std::move(palette)));
    bitmap->cache_ = std::move(cache);
    return bitmap;
}

std::unique_ptr<IndexedBitmap> IndexedBitmap::createRam(
        std::uint32_t width, std::uint32_t height, const BitmapPalette& palette,
        std::uint8_t fill) {
    std::unique_ptr<IndexedBitmap> bitmap(
        new IndexedBitmap({}, width, height, (width + 1u) / 2u, palette));
    const auto nibble = static_cast<std::uint8_t>(fill & 0x0Fu);
    bitmap->cache_.assign(ramBytesFor(width, height, false),
                          static_cast<std::uint8_t>(nibble << 4 | nibble));
    bitmap->ram_ = true;
    return bitmap;
}

std::unique_ptr<IndexedBitmap> IndexedBitmap::createMask(std::uint32_t width,
                                                         std::uint32_t height) {
    std::unique_ptr<IndexedBitmap> bitmap(
        new IndexedBitmap({}, width, height, (width + 7u) / 8u, BitmapPalette{}));
    bitmap->cache_.assign(ramBytesFor(width, height, true), 0);
    bitmap->ram_ = true;
    bitmap->mask_ = true;
    return bitmap;
}

int IndexedBitmap::pixel(std::int64_t x, std::int64_t y) const noexcept {
    if (x < 0 || y < 0 || x >= width_ || y >= height_ || cache_.empty()) return -1;
    const auto row = cache_.data() + static_cast<std::size_t>(y) * stride_;
    if (mask_) return (row[x >> 3] >> (7 - (x & 7))) & 1;
    return (x & 1) == 0 ? row[x >> 1] >> 4 : row[x >> 1] & 0x0F;
}

void IndexedBitmap::setPixel(std::uint32_t x, std::uint32_t y, std::uint8_t value) noexcept {
    if (!ram_ || x >= width_ || y >= height_) return;
    auto& byte = cache_[static_cast<std::size_t>(y) * stride_ + (mask_ ? x >> 3 : x >> 1)];
    if (mask_) {
        const auto bit = static_cast<std::uint8_t>(0x80u >> (x & 7));
        byte = value ? byte | bit : byte & ~bit;
    } else if ((x & 1) == 0) {
        byte = static_cast<std::uint8_t>((byte & 0x0F) | (value << 4));
    } else {
        byte = static_cast<std::uint8_t>((byte & 0xF0) | (value & 0x0F));
    }
}

const std::uint8_t* IndexedBitmap::packedRows(
        std::uint32_t first, std::uint32_t count,
        std::vector<std::uint8_t>& scratch) const {
    if (count == 0 || first >= height_ || count > height_ - first)
        throw std::out_of_range("QIMG row range is outside the image");
    if (!cache_.empty()) return cache_.data() + static_cast<std::size_t>(first) * stride_;
    scratch.resize(static_cast<std::size_t>(count) * stride_);
    const auto offset = HeaderSize + static_cast<std::uint64_t>(first) * stride_;
    if (source_->readAt(offset, scratch.data(), scratch.size()) != scratch.size())
        throw std::runtime_error("QIMG pixel data could not be read");
    return scratch.data();
}

bool IndexedBitmap::readRow(std::uint32_t row,
                            std::vector<std::uint8_t>& pixels) const {
    if (row >= height_) return false;
    std::vector<std::uint8_t> scratch;
    const auto* packed = packedRows(row, 1, scratch);
    pixels.resize(width_);
    for (std::uint32_t x = 0; x < width_; ++x) {
        if (mask_) {
            pixels[x] = (packed[x >> 3] >> (7 - (x & 7u))) & 1u;
            continue;
        }
        const auto byte = packed[x / 2u];
        pixels[x] = static_cast<std::uint8_t>((x & 1u) == 0 ? byte >> 4 : byte & 0x0Fu);
    }
    return true;
}

BitmapRegistry::BitmapRegistry(std::shared_ptr<runtime::StorageService> storage)
    : storage_(std::move(storage)) {}

BitmapHandle BitmapRegistry::load(const std::string& path) {
    if (!storage_)
        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                    "storage service unavailable");
    if (nextHandle_ == 0 || nextHandle_ == std::numeric_limits<BitmapHandle>::max())
        throw std::runtime_error("too many bitmap resources");
    auto bitmap = IndexedBitmap::open(storage_->openRead(path));
    const auto handle = nextHandle_++;
    loaded_.emplace(handle, std::move(bitmap));
    return handle;
}

BitmapHandle BitmapRegistry::add(std::unique_ptr<IndexedBitmap> bitmap) {
    if (nextHandle_ == 0 || nextHandle_ == std::numeric_limits<BitmapHandle>::max())
        throw std::runtime_error("too many bitmap resources");
    const auto bytes = bitmap->ramBytes();
    if (bytes > IndexedBitmap::RamImageMaxBytes ||
        bytes > IndexedBitmap::RamBudgetBytes - ramUsed_)
        throw std::invalid_argument("not enough image memory");
    const auto handle = nextHandle_++;
    loaded_.emplace(handle, std::move(bitmap));
    ramUsed_ += bytes;
    return handle;
}

void BitmapRegistry::unload(BitmapHandle handle) {
    const auto found = loaded_.find(handle);
    if (found == loaded_.end()) throw std::invalid_argument("unknown bitmap handle");
    ramUsed_ -= found->second->ramBytes();
    loaded_.erase(found);
}

const IndexedBitmap& BitmapRegistry::get(BitmapHandle handle) const {
    const auto found = loaded_.find(handle);
    if (found == loaded_.end()) throw std::invalid_argument("unknown bitmap handle");
    return *found->second;
}

BitmapHandle BitmapRegistry::loadMask(const std::string& path) {
    if (!storage_)
        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                    "storage service unavailable");
    const auto source = IndexedBitmap::open(storage_->openRead(path));
    const auto info = source->info();
    auto mask = IndexedBitmap::createMask(info.width, info.height);
    std::vector<std::uint8_t> row;
    for (std::uint32_t y = 0; y < info.height; ++y) {
        source->readRow(y, row);
        for (std::uint32_t x = 0; x < info.width; ++x)
            if (row[x] != 0) mask->setPixel(x, y, 1);
    }
    return add(std::move(mask));
}

void BitmapRegistry::save(BitmapHandle handle, const std::string& path, bool force) {
    const auto& bitmap = get(handle);
    BitmapPalette palette{};
    for (std::size_t i = 0; i < 16; ++i) {
        const auto v = static_cast<std::uint8_t>(i ? 255 : 0);
        palette[i] = bitmap.isMask() ? BitmapRgb{v, v, v} : bitmap.palette()[i];
    }
    saveRows(path, force, bitmap.info().width, bitmap.info().height, palette,
             [&](std::uint32_t y, std::vector<std::uint8_t>& row) { bitmap.readRow(y, row); });
}

void BitmapRegistry::saveRows(const std::string& path, bool force, std::uint32_t width,
                              std::uint32_t height, const BitmapPalette& palette,
                              const RowSource& rows) {
    if (!storage_)
        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                    "storage service unavailable");
    if (!force && storage_->exists(path))
        throw std::invalid_argument("file exists; use FORCE to overwrite");
    std::array<std::uint8_t, IndexedBitmap::HeaderSize> header{};
    header[0] = 'Q'; header[1] = 'I'; header[2] = 'M'; header[3] = 'G';
    header[4] = IndexedBitmap::Version;
    header[5] = 4;
    const auto stride = (width + 1u) / 2u;
    const std::uint32_t payload = stride * height;
    header[6] = width & 0xFF; header[7] = width >> 8;
    header[8] = height & 0xFF; header[9] = height >> 8;
    header[10] = stride & 0xFF; header[11] = stride >> 8;
    for (int i = 0; i < 4; ++i) header[12 + i] = (payload >> (8 * i)) & 0xFF;
    for (std::size_t i = 0; i < 16; ++i)
        std::copy(palette[i].begin(), palette[i].end(), header.begin() + 16 + i * 3);
    auto out = storage_->openWrite(path);
    try {
        out->write(header.data(), header.size());
        std::vector<std::uint8_t> row, packed(stride);
        for (std::uint32_t y = 0; y < height; ++y) {
            rows(y, row);
            std::fill(packed.begin(), packed.end(), 0);
            for (std::uint32_t x = 0; x < width; ++x)
                packed[x >> 1] |= (x & 1) ? (row[x] & 0x0F) : (row[x] << 4);
            out->write(packed.data(), packed.size());
        }
        out->close();
    } catch (...) {
        // A full or failing drive must not leave a truncated image behind.
        try { out->close(); } catch (...) {}
        try { storage_->remove(path); } catch (...) {}
        throw;
    }
}

IndexedBitmap& BitmapRegistry::mutableGet(BitmapHandle handle) {
    const auto found = loaded_.find(handle);
    if (found == loaded_.end()) throw std::invalid_argument("unknown bitmap handle");
    return *found->second;
}

} // namespace ql32::graphics
