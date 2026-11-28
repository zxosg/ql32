#pragma once

#include "ql32/graphics/frame_presenter.hpp"
#include "ql32/platform/esp32_cyd/graphics.hpp"

#include <functional>
#include <vector>

namespace ql32::platform::esp32_cyd {

class Ili9341FramePresenter final : public graphics::FramePresenter {
public:
    Ili9341FramePresenter(CydIli9341Display& display,
                          std::function<void(graphics::Rect)> restoreOverlay,
                          std::function<void()> rotationChanged);

    void present(const graphics::Frame& frame) override;
    bool presentRows(std::uint32_t width, std::uint32_t height,
                    const std::array<graphics::RgbColor, 256>& palette,
                    const graphics::FramePresenter::RowProvider& rowProvider) override;
    bool presentRowsRegion(std::uint32_t width, std::uint32_t height,
                           const std::array<graphics::RgbColor, 256>& palette,
                           graphics::Rect region,
                           const graphics::FramePresenter::RowProvider& rowProvider) override;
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
    CydIli9341Display& display_;
    std::function<void(graphics::Rect)> restoreOverlay_;
    std::function<void()> rotationChanged_;
    std::vector<std::uint16_t> row_;
    std::vector<graphics::ColorIndex> indexedRow_;
    std::uint16_t rotationDegrees_ = 0;
    std::function<void(std::uint8_t)> backlightSink_;
    std::uint8_t backlightLevel_ = 255;
};

} // namespace ql32::platform::esp32_cyd
