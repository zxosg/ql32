#pragma once

#include "ql32/graphics/service.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace ql32::graphics {

struct Frame {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::array<RgbColor, 256> palette{};
    std::vector<ColorIndex> pixels;
};

class FramePresenter {
public:
    using RowProvider =
        std::function<void(std::uint32_t, std::vector<ColorIndex>&)>;

    virtual ~FramePresenter() = default;
    virtual void present(const Frame& frame) = 0;
    // Low-memory presenters can consume one composed row at a time instead
    // of requiring a full-screen indexed frame allocation.
    virtual bool presentRows(std::uint32_t, std::uint32_t,
                             const std::array<RgbColor, 256>&,
                             const RowProvider&) { return false; }
    // Present a clipped region. The row provider supplies exactly region.width
    // palette indices for each requested screen row. Presenters that do not
    // support partial updates can return false and let the service redraw fully.
    virtual bool presentRowsRegion(std::uint32_t, std::uint32_t,
                                   const std::array<RgbColor, 256>&, Rect,
                                   const RowProvider&) { return false; }
    virtual WindowInfo setRotation(std::uint16_t) {
        throw std::runtime_error("display rotation unsupported");
    }
    // Called after the owning graphics service updates its geometry to the
    // dimensions returned by setRotation(). Platform overlays can safely
    // reconfigure at this point.
    virtual void rotationApplied() {}
    // Backlight level 0..255, or -1 when the display backlight is fixed.
    virtual int backlight() const { return -1; }
    virtual bool setBacklight(std::uint8_t) { return false; }
};

} // namespace ql32::graphics
