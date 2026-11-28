#pragma once

#include "ql32/graphics/frame_presenter.hpp"
#include "ql32/platform/tenstar_esp32s3/graphics.hpp"

#include <functional>
#include <vector>

namespace ql32::platform::tenstar_esp32s3 {

class St7789FramePresenter final : public graphics::FramePresenter {
public:
    St7789FramePresenter(TenstarSt7789Display& display,
                         std::function<void(graphics::Rect)> restoreOverlay,
                         std::function<void()> rotationChanged);
    void present(const graphics::Frame&) override;
    bool presentRows(std::uint32_t, std::uint32_t,
                     const std::array<graphics::RgbColor, 256>&,
                     const RowProvider&) override;
    bool presentRowsRegion(std::uint32_t, std::uint32_t,
                           const std::array<graphics::RgbColor, 256>&,
                           graphics::Rect, const RowProvider&) override;
    graphics::WindowInfo setRotation(std::uint16_t degrees) override;
    void rotationApplied() override;
    // The sink drives the backlight pin; without one the backlight is fixed.
    void beginBacklight(std::function<void(std::uint8_t)> sink) {
        backlightSink_ = std::move(sink);
        backlightLevel_ = 255;
        if (backlightSink_) backlightSink_(255);
    }
    int backlight() const override { return backlightSink_ ? backlightLevel_ : -1; }
    bool setBacklight(std::uint8_t level) override {
        if (!backlightSink_) return false;
        backlightLevel_ = level;
        backlightSink_(level);
        return true;
    }

private:
    TenstarSt7789Display& display_;
    std::function<void(graphics::Rect)> restoreOverlay_;
    std::function<void()> rotationChanged_;
    std::vector<std::uint16_t> row_;
    std::vector<graphics::ColorIndex> indexedRow_;
    std::uint16_t rotationDegrees_ = 0;
    std::function<void(std::uint8_t)> backlightSink_;
    std::uint8_t backlightLevel_ = 255;
};

} // namespace ql32::platform::tenstar_esp32s3
