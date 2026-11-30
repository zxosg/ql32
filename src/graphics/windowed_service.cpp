#include "ql32/graphics/windowed_service.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <new>
#include <stdexcept>
#include <vector>

#include "ql32/runtime/error.hpp"

namespace ql32::graphics {
namespace {

constexpr std::array<RgbColor, 16> basePalette{{
    {0, 0, 0}, {0, 0, 255}, {255, 0, 0}, {255, 0, 255},
    {0, 255, 0}, {0, 255, 255}, {255, 255, 0}, {255, 255, 255},
    {85, 85, 85}, {85, 85, 255}, {255, 85, 85}, {255, 85, 255},
    {85, 255, 85}, {85, 255, 255}, {255, 255, 85}, {192, 192, 192}
}};

std::uint8_t scale(std::uint8_t value, std::uint8_t maximum) {
    return static_cast<std::uint8_t>(static_cast<unsigned>(value) * 255u / maximum);
}

Rect intersect(Rect first, Rect second) {
    const auto left = std::max<std::int64_t>(first.x, second.x);
    const auto top = std::max<std::int64_t>(first.y, second.y);
    const auto right = std::min<std::int64_t>(
        static_cast<std::int64_t>(first.x) + first.width,
        static_cast<std::int64_t>(second.x) + second.width);
    const auto bottom = std::min<std::int64_t>(
        static_cast<std::int64_t>(first.y) + first.height,
        static_cast<std::int64_t>(second.y) + second.height);
    if (left >= right || top >= bottom) return {};
    return {static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
            static_cast<std::uint32_t>(right - left),
            static_cast<std::uint32_t>(bottom - top)};
}

Rect unite(Rect first, Rect second) {
    if (first.width == 0 || first.height == 0) return second;
    if (second.width == 0 || second.height == 0) return first;
    const auto left = std::min<std::int64_t>(first.x, second.x);
    const auto top = std::min<std::int64_t>(first.y, second.y);
    const auto right = std::max<std::int64_t>(
        static_cast<std::int64_t>(first.x) + first.width,
        static_cast<std::int64_t>(second.x) + second.width);
    const auto bottom = std::max<std::int64_t>(
        static_cast<std::int64_t>(first.y) + first.height,
        static_cast<std::int64_t>(second.y) + second.height);
    return {static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
            static_cast<std::uint32_t>(right - left),
            static_cast<std::uint32_t>(bottom - top)};
}

} // namespace

WindowedService::WindowedService(std::uint32_t screenWidth, std::uint32_t screenHeight,
                                 std::shared_ptr<FramePresenter> presenter,
                                 std::shared_ptr<const CanvasRasterOps> rasterOps)
    : manager_(screenWidth, screenHeight, std::move(rasterOps)),
      presenter_(std::move(presenter)) {
    for (std::size_t index = 0; index < palette_.size(); ++index)
        palette_[index] = defaultPaletteColor(static_cast<std::uint16_t>(index));
}

void WindowedService::discardFrozenWindows() {
    if (frozenWindows_.empty()) return;
    Rect dirty{};
    std::vector<SessionId> owners;
    for (const auto id : frozenWindows_) {
        const auto state = manager_.windowState(id);
        dirty = unite(dirty, state.screenClip);
        owners.push_back(state.owner);
        manager_.close(id);
    }
    std::vector<WindowId>().swap(frozenWindows_);
    std::sort(owners.begin(), owners.end());
    owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
    for (const auto owner : owners) manager_.releaseTaskViewportIfUnused(owner);
    presentRegion(dirty);
}

std::size_t WindowedService::releaseFrozenImages() {
    if (frozenWindows_.empty()) return 0;
    std::size_t bytes = 0;
    std::vector<SessionId> owners;
    for (const auto id : frozenWindows_) {
        bytes += manager_.canvas(id).storageBytes();
        owners.push_back(manager_.windowState(id).owner);
        manager_.close(id);
    }
    std::vector<WindowId>().swap(frozenWindows_);
    for (const auto owner : owners) manager_.releaseTaskViewportIfUnused(owner);
    discardPresentationBuffer();
    return bytes;
}

WindowId WindowedService::ensureWindow(SessionId session, ChannelId channel) {
    if (session == 0) throw std::invalid_argument("graphics session must be valid");
    const SurfaceKey key{session, channel};
    const auto found = sessionWindows_.find(key);
    if (found != sessionWindows_.end()) return found->second;
    // Completed tasks leave their last composed pixels visible on write-only
    // displays. Keep those canvases for capture until a later session draws.
    discardFrozenWindows();
    discardPresentationBuffer();
    const auto defaultBounds = defaultWindowBounds_.find(channel);
    // Without an explicit default, size the canvas to the task's viewport so a
    // tiled worker never allocates (then shrinks) a full-screen buffer.
    const auto viewport = manager_.taskViewport(session);
    const auto bounds = defaultBounds != defaultWindowBounds_.end() ? defaultBounds->second :
        Rect{0, 0, std::max(1u, std::min(viewport.canvasWidth, manager_.screenWidth())),
             std::max(1u, std::min(viewport.canvasHeight, manager_.screenHeight()))};
    requireCanvasMemory(bounds);
    const auto id = manager_.create(session, bounds,
                                   PixelDepth::Four);
    sessionWindows_.emplace(key, id);
    return id;
}

void WindowedService::requireCanvasMemory(Rect bounds) const {
    if (!canvasAdmission_) return;
    const auto bytes = (static_cast<std::size_t>(bounds.width) * bounds.height + 1) / 2;
    if (const auto failure = canvasAdmission_(bytes))
        throw runtime::ServiceError(runtime::ServiceErrorCode::OutOfMemory, *failure);
}

WindowId WindowedService::windowForSession(SessionId session) {
    return ensureWindow(session);
}

std::optional<ChannelId> WindowedService::channelForWindow(SessionId session,
                                                            WindowId window) const {
    for (const auto& [key, id] : sessionWindows_)
        if (key.session == session && id == window) return key.channel;
    return std::nullopt;
}

void WindowedService::setDefaultWindowBounds(ChannelId channel, Rect bounds) {
    if (bounds.width == 0 || bounds.height == 0)
        throw std::invalid_argument("window size must be positive");
    defaultWindowBounds_[channel] = bounds;
}

bool WindowedService::setDisplaySize(std::uint32_t width, std::uint32_t height) {
    lastDisplayResizeDiscardedWindows_ = false;
    if (width == 0 || height == 0 ||
        width > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()) ||
        height > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()))
        return false;
    const auto oldWidth = manager_.screenWidth();
    const auto oldHeight = manager_.screenHeight();
    if (oldWidth == width && oldHeight == height) return true;

    auto resizedDefaults = defaultWindowBounds_;
    for (auto& [channel, bounds] : resizedDefaults) {
        (void)channel;
        const auto old = bounds;
        if (old.x == 0 && old.width == oldWidth) bounds.width = width;
        if (old.y == 0 && old.height == oldHeight) bounds.height = height;
        else if (old.y == 0 && old.x == 0 && old.width == oldWidth &&
                 static_cast<std::uint64_t>(old.height) < oldHeight) {
            const auto bottomMargin = oldHeight - old.height;
            bounds.height = height > bottomMargin ? height - bottomMargin : height;
        }
        if (old.y != 0 &&
            static_cast<std::uint64_t>(old.y) + old.height == oldHeight) {
            bounds.y = static_cast<std::int32_t>(height > old.height ? height - old.height : 0);
            bounds.height = std::min(bounds.height, height);
        }
        if (bounds.height == 0) bounds.height = 1;
    }

    struct WindowResize { WindowId id; Rect oldBounds; Rect newBounds; };
    std::vector<WindowResize> windowsToResize;
    std::map<SessionId, TaskViewport> oldViewports;
    for (const auto& [key, id] : sessionWindows_) {
        oldViewports.emplace(key.session, manager_.taskViewport(key.session));
        const auto oldDefault = defaultWindowBounds_.find(key.channel);
        const auto nextDefault = resizedDefaults.find(key.channel);
        if (oldDefault == defaultWindowBounds_.end() || nextDefault == resizedDefaults.end())
            continue;
        const auto viewport = manager_.taskViewport(key.session);
        const auto state = manager_.windowState(id);
        const auto expectedX = static_cast<std::int64_t>(viewport.originX) +
                               viewport.offsetX + oldDefault->second.x;
        const auto expectedY = static_cast<std::int64_t>(viewport.originY) +
                               viewport.offsetY + oldDefault->second.y;
        if (state.bounds.x == expectedX && state.bounds.y == expectedY &&
            state.bounds.width == oldDefault->second.width &&
            state.bounds.height == oldDefault->second.height)
            windowsToResize.push_back({id, oldDefault->second, nextDefault->second});
    }

    manager_.setScreenSize(width, height);
    try {
        std::map<SessionId, TaskViewport> viewports;
        for (const auto& [session, originalViewport] : oldViewports) {
            auto viewport = originalViewport;
            if (viewport.originX == 0 && viewport.originY == 0 &&
                viewport.offsetX == 0 && viewport.offsetY == 0 &&
                viewport.canvasWidth == oldWidth && viewport.canvasHeight == oldHeight) {
                viewport.canvasWidth = width;
                viewport.canvasHeight = height;
                viewports[session] = viewport;
            }
        }
        for (const auto& [session, viewport] : viewports)
            manager_.setTaskViewport(session, viewport);
        for (const auto& window : windowsToResize)
            manager_.setBounds(window.id, window.newBounds);
    } catch (...) {
        for (auto window = windowsToResize.rbegin(); window != windowsToResize.rend(); ++window) {
            try { manager_.setBounds(window->id, window->oldBounds); } catch (...) {}
        }
        for (const auto& [session, viewport] : oldViewports) {
            try { manager_.setTaskViewport(session, viewport); } catch (...) {}
        }
        manager_.setScreenSize(oldWidth, oldHeight);

        // A canvas resize can fail while allocating its replacement buffer.
        // Retry the screen change with a clean set of canvases so active tasks
        // survive the mode change and recreate windows on their next draw.
        for (const auto& [key, id] : sessionWindows_) {
            (void)key;
            try { manager_.close(id); } catch (...) {}
        }
        sessionWindows_.clear();
        for (const auto id : frozenWindows_) {
            try {
                const auto owner = manager_.windowState(id).owner;
                manager_.close(id);
                manager_.releaseTaskViewportIfUnused(owner);
            } catch (...) {}
        }
        frozenWindows_.clear();
        manager_.clearWindows();
        textCursors_.clear();
        graphicsCursors_.clear();
        manager_.setScreenSize(width, height);
        defaultWindowBounds_ = std::move(resizedDefaults);
        lastDisplayResizeDiscardedWindows_ = true;
        if (consoleClearCallback_) consoleClearCallback_();
        if (consoleTextPositionCallback_) consoleTextPositionCallback_(0, 0);
        if (consoleBoundsCallback_) {
            const auto console = defaultWindowBounds_.find(0);
            if (console != defaultWindowBounds_.end()) consoleBoundsCallback_(console->second);
        }
        discardPresentationBuffer();
        present();
        return true;
    }

    defaultWindowBounds_ = std::move(resizedDefaults);
    if (consoleBoundsCallback_) {
        const auto console = defaultWindowBounds_.find(0);
        if (console != defaultWindowBounds_.end()) consoleBoundsCallback_(console->second);
    }
    discardPresentationBuffer();
    present();
    return true;
}

IndexedCanvas& WindowedService::canvas(SessionId session, ChannelId channel) {
    return manager_.canvas(ensureWindow(session, channel));
}

Rect WindowedService::screenRegion(SessionId session, ChannelId channel,
                                   std::int64_t x,
                                   std::int64_t y, std::int64_t width,
                                   std::int64_t height) {
    if (width <= 0 || height <= 0) return {};
    const auto id = ensureWindow(session, channel);
    const auto& target = manager_.canvas(id);
    const auto state = manager_.windowState(id);
    const auto localLeft = std::max<std::int64_t>(0, x);
    const auto localTop = std::max<std::int64_t>(0, y);
    const auto localRight = std::min<std::int64_t>(target.width(), x + width);
    const auto localBottom = std::min<std::int64_t>(target.height(), y + height);
    if (localLeft >= localRight || localTop >= localBottom) return {};
    const Rect translated{
        static_cast<std::int32_t>(static_cast<std::int64_t>(state.bounds.x) + localLeft),
        static_cast<std::int32_t>(static_cast<std::int64_t>(state.bounds.y) + localTop),
        static_cast<std::uint32_t>(localRight - localLeft),
        static_cast<std::uint32_t>(localBottom - localTop)};
    return intersect(translated, state.screenClip);
}

void WindowedService::setInk(SessionId session, ColorIndex color) {
    setInk(session, 1, color);
}

void WindowedService::setInk(SessionId session, ChannelId channel, ColorIndex color) {
    auto& target = canvas(session, channel);
    target.setInk(color);
    if (channel == 0 && consoleColorsCallback_)
        consoleColorsCallback_(target.ink(), target.paper());
}

void WindowedService::setPaper(SessionId session, ColorIndex color) {
    setPaper(session, 1, color);
}

void WindowedService::setPaper(SessionId session, ChannelId channel, ColorIndex color) {
    auto& target = canvas(session, channel);
    target.setPaper(color);
    if (channel == 0 && consoleColorsCallback_)
        consoleColorsCallback_(target.ink(), target.paper());
}

void WindowedService::setOverMode(SessionId session, OverMode mode) {
    setOverMode(session, 1, mode);
}

void WindowedService::setOverMode(SessionId session, ChannelId channel, OverMode mode) {
    canvas(session, channel).setOverMode(mode);
}

void WindowedService::line(SessionId session, Point from, Point to) {
    line(session, 1, from, to);
}

void WindowedService::line(SessionId session, ChannelId channel, Point from, Point to) {
    canvas(session, channel).line(from, to);
    graphicsCursors_[SurfaceKey{session, channel}] = to;
    const auto left = std::min<std::int64_t>(from.x, to.x);
    const auto top = std::min<std::int64_t>(from.y, to.y);
    const auto width = std::abs(static_cast<std::int64_t>(from.x) - to.x) + 1;
    const auto height = std::abs(static_cast<std::int64_t>(from.y) - to.y) + 1;
    presentRegion(screenRegion(session, channel, left, top, width, height));
}

void WindowedService::setGraphicsPosition(SessionId session, ChannelId channel,
                                          Point position) {
    (void)canvas(session, channel);
    graphicsCursors_[SurfaceKey{session, channel}] = position;
}

Point WindowedService::graphicsPosition(SessionId session, ChannelId channel) const {
    const auto found = graphicsCursors_.find(SurfaceKey{session, channel});
    return found == graphicsCursors_.end() ? Point{} : found->second;
}

void WindowedService::pixel(SessionId session, Point position) {
    pixel(session, 1, position);
}

void WindowedService::pixel(SessionId session, ChannelId channel, Point position) {
    auto& target = canvas(session, channel);
    target.plotPixel(position.x, position.y);
    presentRegion(screenRegion(session, channel, position.x, position.y, 1, 1));
}

ColorIndex WindowedService::inkColor(SessionId session, ChannelId channel) {
    return canvas(session, channel).ink();
}

ColorIndex WindowedService::paperColor(SessionId session, ChannelId channel) {
    return canvas(session, channel).paper();
}

void WindowedService::applyChannelDefaults(SessionId session, bool allSessions,
                                           ColorIndex ink, ColorIndex paper) {
    std::vector<SurfaceKey> keys;
    for (const auto& entry : sessionWindows_)
        if (allSessions || entry.first.session == session) keys.push_back(entry.first);
    for (const auto& key : keys) {
        auto& target = canvas(key.session, key.channel);
        target.setInk(ink);
        target.setPaper(paper);
        target.setOverMode(OverMode::Set);
        textFonts_.erase(key);
        graphicsFonts_.erase(key);
        if (key.channel == 0 && consoleColorsCallback_)
            consoleColorsCallback_(ink, paper);
    }
}

bool WindowedService::readRow(SessionId session, ChannelId channel, Point start,
                              std::size_t count, std::uint8_t* out) {
    auto& source = canvas(session, channel);
    if (start.x < 0 || start.y < 0 || static_cast<std::uint32_t>(start.y) >= source.height() ||
        static_cast<std::uint64_t>(start.x) + count > source.width())
        return false;
    for (std::size_t i = 0; i < count; ++i)
        out[i] = static_cast<std::uint8_t>(source.pixel(
            static_cast<std::uint32_t>(start.x) + static_cast<std::uint32_t>(i),
            static_cast<std::uint32_t>(start.y)));
    return true;
}

void WindowedService::drawIndexedRow(SessionId session, ChannelId channel,
                                     Point topLeft, const std::uint8_t* pixels,
                                     std::size_t count,
                                     std::optional<ColorIndex> transparentIndex) {
    if (!pixels && count != 0) throw std::invalid_argument("bitmap row is null");
    auto& target = canvas(session, channel);
    for (std::size_t offset = 0; offset < count; ++offset) {
        const auto color = pixels[offset];
        if (transparentIndex && color == *transparentIndex) continue;
        const auto x = static_cast<std::int64_t>(topLeft.x) +
            static_cast<std::int64_t>(offset);
        if (x < std::numeric_limits<std::int32_t>::min() ||
            x > std::numeric_limits<std::int32_t>::max()) continue;
        target.setPixel(static_cast<std::int32_t>(x), topLeft.y, color);
    }
    if (count != 0)
        presentRegion(screenRegion(session, channel, topLeft.x, topLeft.y,
                                   static_cast<std::int64_t>(count), 1));
}

void WindowedService::drawPackedImage(SessionId session, ChannelId channel,
                                      Point topLeft, const std::uint8_t* packed,
                                      std::uint32_t stride, std::uint32_t width,
                                      std::uint32_t height,
                                      std::optional<ColorIndex> key) {
    if (!packed || width == 0 || height == 0 ||
        stride < (static_cast<std::uint64_t>(width) + 1u) / 2u)
        throw std::invalid_argument("bitmap rows are invalid");
    auto& target = canvas(session, channel);
    const std::int64_t cw = target.width();
    const std::int64_t ch = target.height();
    const std::int64_t x0 = std::max<std::int64_t>(0, -static_cast<std::int64_t>(topLeft.x));
    const std::int64_t x1 = std::min<std::int64_t>(width, cw - topLeft.x);
    const std::int64_t y0 = std::max<std::int64_t>(0, -static_cast<std::int64_t>(topLeft.y));
    const std::int64_t y1 = std::min<std::int64_t>(height, ch - topLeft.y);
    if (x0 >= x1 || y0 >= y1) return;
    for (std::int64_t y = y0; y < y1; ++y) {
        const auto* row = packed + static_cast<std::size_t>(y) * stride;
        const auto py = static_cast<std::int32_t>(topLeft.y + y);
        for (std::int64_t x = x0; x < x1; ++x) {
            const auto byte = row[x / 2];
            const auto color = static_cast<ColorIndex>((x & 1) == 0 ? byte >> 4 : byte & 0x0F);
            if (key && color == *key) continue;
            target.setPixel(static_cast<std::int32_t>(topLeft.x + x), py, color);
        }
    }
    presentRegion(screenRegion(session, channel, topLeft.x + x0, topLeft.y + y0,
                               x1 - x0, y1 - y0));
}

void WindowedService::rectangle(SessionId session, Point topLeft,
                                std::int32_t width, std::int32_t height) {
    rectangle(session, 1, topLeft, width, height);
}

void WindowedService::rectangle(SessionId session, ChannelId channel, Point topLeft,
                                std::int32_t width, std::int32_t height) {
    canvas(session, channel).rectangle(topLeft, width, height, false);
    presentRegion(screenRegion(session, channel, topLeft.x, topLeft.y, width, height));
}

void WindowedService::fillRectangle(SessionId session, Point topLeft,
                                    std::int32_t width, std::int32_t height) {
    fillRectangle(session, 1, topLeft, width, height);
}

void WindowedService::fillRectangle(SessionId session, ChannelId channel,
                                    Point topLeft, std::int32_t width,
                                    std::int32_t height) {
    canvas(session, channel).rectangle(topLeft, width, height, true);
    presentRegion(screenRegion(session, channel, topLeft.x, topLeft.y, width, height));
}

void WindowedService::copyRegion(SessionId session, ChannelId channel, Rect source,
                                 Point destination, CopyOp op, bool fillVacated) {
    const auto changed = canvas(session, channel).copyRect(
        source, destination, op, fillVacated);
    if (changed.width != 0 && changed.height != 0)
        presentRegion(screenRegion(session, channel, changed.x, changed.y,
                                   changed.width, changed.height));
}

void WindowedService::circle(SessionId session, Point center, std::int32_t radius) {
    circle(session, 1, center, radius);
}

void WindowedService::circle(SessionId session, ChannelId channel, Point center,
                             std::int32_t radius) {
    canvas(session, channel).circle(center, radius, false);
    const auto extent = static_cast<std::int64_t>(radius);
    presentRegion(screenRegion(session, channel,
        static_cast<std::int64_t>(center.x) - extent,
        static_cast<std::int64_t>(center.y) - extent,
        extent * 2 + 1, extent * 2 + 1));
}

void WindowedService::fillCircle(SessionId session, Point center, std::int32_t radius) {
    fillCircle(session, 1, center, radius);
}

void WindowedService::fillCircle(SessionId session, ChannelId channel,
                                 Point center, std::int32_t radius) {
    canvas(session, channel).circle(center, radius, true);
    const auto extent = static_cast<std::int64_t>(radius);
    presentRegion(screenRegion(session, channel,
        static_cast<std::int64_t>(center.x) - extent,
        static_cast<std::int64_t>(center.y) - extent,
        extent * 2 + 1, extent * 2 + 1));
}

void WindowedService::text(SessionId session, Point topLeft, const std::string& value) {
    text(session, 1, topLeft, value);
}

void WindowedService::text(SessionId session, ChannelId channel, Point topLeft,
                           const std::string& value) {
    const auto& selection = graphicsFont(session, channel);
    const auto* selectedFont = selection.font;
    auto& target = canvas(session, channel);
    const Rect dirty = selectedFont ?
        target.text(topLeft, value, *selectedFont, selection.style) :
        target.text(topLeft, value);
    if (dirty.width != 0 && dirty.height != 0)
        presentRegion(screenRegion(session, channel, dirty.x, dirty.y,
                                   dirty.width, dirty.height));
}

void WindowedService::setTextFont(SessionId session, ChannelId channel,
                                  const BitmapFont* font, FontStyle style) {
    textFonts_[{session, channel}] = {font, style};
}

void WindowedService::setGraphicsFont(SessionId session, ChannelId channel,
                                      const BitmapFont* font, FontStyle style) {
    graphicsFonts_[{session, channel}] = {font, style};
}

void WindowedService::resetTextFont(SessionId session, ChannelId channel) {
    textFonts_.erase({session, channel});
}

void WindowedService::resetGraphicsFont(SessionId session, ChannelId channel) {
    graphicsFonts_.erase({session, channel});
}

void WindowedService::clearFontSelections(SessionId session, ChannelId channel) {
    textFonts_.erase({session, channel});
    graphicsFonts_.erase({session, channel});
}

const WindowedService::FontState& WindowedService::textFont(
        SessionId session, ChannelId channel) const {
    static const FontState defaultState{};
    const auto selected = textFonts_.find({session, channel});
    return selected == textFonts_.end() ? defaultState : selected->second;
}

const WindowedService::FontState& WindowedService::graphicsFont(
        SessionId session, ChannelId channel) const {
    static const FontState defaultState{};
    const auto selected = graphicsFonts_.find({session, channel});
    return selected == graphicsFonts_.end() ? defaultState : selected->second;
}

void WindowedService::writeText(SessionId session, const std::string& value) {
    writeText(session, 1, value);
}

bool WindowedService::setTextPosition(SessionId session, ChannelId channel,
                                      std::uint32_t row, std::uint32_t column) {
    if (channel == 0) {
        if (!consoleTextPositionCallback_) return false;
        consoleTextPositionCallback_(row, column);
        return true;
    }
    const auto info = windowInfo(session, channel);
    const auto& selection = textFont(session, channel);
    const auto* selectedFont = selection.font;
    const std::uint32_t cellWidth = selectedFont ? selectedFont->metrics().maxAdvance : 6;
    const std::uint32_t cellHeight = selectedFont ? selectedFont->metrics().lineHeight : 8;
    const auto columns = std::max<std::uint32_t>(1, info.width / cellWidth);
    const auto rows = std::max<std::uint32_t>(1, info.height / cellHeight);
    const auto boundedColumn = std::min(column, columns - 1);
    const auto boundedRow = std::min(row, rows - 1);
    textCursors_[{session, channel}] = {
        static_cast<std::int32_t>(boundedColumn * cellWidth),
        static_cast<std::int32_t>(boundedRow * cellHeight)};
    return true;
}

void WindowedService::writeText(SessionId session, ChannelId channel,
                                const std::string& value) {
    if (channel == 0) return;
    const SurfaceKey key{session, channel};
    auto& cursor = textCursors_[key];
    const auto info = windowInfo(session, channel);
    const auto& selection = textFont(session, channel);
    const auto* selectedFont = selection.font;
    const std::int32_t cellWidth = selectedFont ? selectedFont->metrics().maxAdvance : 6;
    const std::int32_t cellHeight = selectedFont ? selectedFont->metrics().lineHeight : 8;
    const auto columns = std::max<std::uint32_t>(1, info.width / cellWidth);
    const auto rows = std::max<std::uint32_t>(1, info.height / cellHeight);
    const auto maxX = static_cast<std::int32_t>(columns * cellWidth);
    const auto maxY = static_cast<std::int32_t>(rows * cellHeight);
    const auto id = ensureWindow(session, channel);
    const auto& bounds = manager_.windowState(id).bounds;
    auto& target = manager_.canvas(id);
    Rect dirty{};
    bool scrolled = false;
    cursor.x = std::clamp(cursor.x, 0, std::max(0, maxX - cellWidth));
    cursor.y = std::clamp(cursor.y, 0, std::max(0, maxY - cellHeight));
    struct PendingTextRun {
        Point position;
        std::uint64_t scrollRowsBefore;
        std::string text;
    };
    std::vector<PendingTextRun> pendingRuns;
    pendingRuns.reserve(std::min<std::size_t>(value.size() / columns + 1, rows + 1));
    std::uint64_t scrollRows = 0;
    std::string run;
    run.reserve(std::min<std::size_t>(value.size(), columns));
    Point runPosition = cursor;
    std::uint64_t runScrollRows = 0;
    const auto flushRun = [&] {
        if (run.empty()) return;
        pendingRuns.push_back({runPosition, runScrollRows, std::move(run)});
        run.clear();
    };
    for (std::size_t offset = 0; offset < value.size();) {
        const auto raw = static_cast<std::uint8_t>(value[offset]);
        if (raw == '\r') {
            ++offset;
            continue;
        }
        if (raw == '\n') {
            flushRun();
            cursor.x = 0;
            cursor.y += cellHeight;
            ++offset;
        } else {
            const auto character = selectedFont ? nextAsciiCharacter(value, offset) :
                static_cast<std::uint8_t>(raw < 128 ? value[offset++] : '?');
            std::int32_t advance = cellWidth;
            if (selectedFont) {
                FontGlyph glyph{};
                selectedFont->readGlyph(character, glyph);
                advance = glyph.advance;
            }
            if (cursor.x + advance > maxX) {
                flushRun();
                cursor.x = 0;
                cursor.y += cellHeight;
            }
            if (run.empty()) {
                runPosition = cursor;
                runScrollRows = scrollRows;
            }
            run.push_back(static_cast<char>(character));
            cursor.x += advance;
        }
        if (cursor.y + cellHeight - 1 >= maxY) {
            flushRun();
            scrollRows += cellHeight;
            cursor.y = std::max(0, cursor.y - cellHeight);
            scrolled = true;
        }
    }
    flushRun();
    if (scrolled)
        target.scrollUp(static_cast<std::uint32_t>(std::min<std::uint64_t>(
            scrollRows, target.height())));
    for (const auto& pending : pendingRuns) {
        Point position = pending.position;
        if (scrolled) {
            // Text written before later scrolls moves up with the existing
            // canvas. Runs already below the bottom edge were clipped before
            // those scrolls and must remain invisible.
            if (position.y < 0 || position.y + cellHeight > maxY) continue;
            const auto laterScrollRows = scrollRows - pending.scrollRowsBefore;
            const auto finalY = static_cast<std::int64_t>(position.y) - laterScrollRows;
            if (finalY + cellHeight <= 0 || finalY >= maxY) continue;
            position.y = static_cast<std::int32_t>(finalY);
        }
        const Rect runDirty = selectedFont ?
            target.printText(position, pending.text, *selectedFont, selection.style) :
            target.printText(position, pending.text);
        dirty = unite(dirty, runDirty);
    }
    if (scrolled) dirty = {0, 0, target.width(), target.height()};
    if (dirty.width != 0 && dirty.height != 0) {
        const Rect translated{
            static_cast<std::int32_t>(static_cast<std::int64_t>(bounds.x) + dirty.x),
            static_cast<std::int32_t>(static_cast<std::int64_t>(bounds.y) + dirty.y),
            dirty.width, dirty.height};
        const Rect screenDirty = intersect(
            translated, manager_.windowState(id).screenClip);
        const auto batch = textOutputBatches_.find(key);
        if (batch != textOutputBatches_.end() && batch->second.depth != 0)
            batch->second.dirty = unite(batch->second.dirty, screenDirty);
        else
            presentRegion(screenDirty);
    }
}

void WindowedService::beginTextOutputBatch(SessionId session, ChannelId channel) {
    if (channel == 0) {
        if (consoleOutputBatchBeginCallback_) consoleOutputBatchBeginCallback_();
        return;
    }
    ++textOutputBatches_[{session, channel}].depth;
}

void WindowedService::endTextOutputBatch(SessionId session, ChannelId channel) {
    if (channel == 0) {
        if (consoleOutputBatchEndCallback_) consoleOutputBatchEndCallback_();
        return;
    }
    const SurfaceKey key{session, channel};
    const auto batch = textOutputBatches_.find(key);
    if (batch == textOutputBatches_.end() || batch->second.depth == 0) return;
    if (--batch->second.depth != 0) return;
    const Rect dirty = batch->second.dirty;
    textOutputBatches_.erase(batch);
    presentRegion(dirty);
}

void WindowedService::flushTextOutputBatches(SessionId session) {
    for (auto batch = textOutputBatches_.begin(); batch != textOutputBatches_.end();) {
        if (batch->first.session != session) {
            ++batch;
            continue;
        }
        const Rect dirty = batch->second.dirty;
        batch = textOutputBatches_.erase(batch);
        presentRegion(dirty);
    }
    flushPendingPresentation();
}

void WindowedService::beginPresentationBatch(SessionId session) {
    if (session == 0) throw std::invalid_argument("graphics session must be valid");
    ++presentationBatchDepth_;
}

void WindowedService::endPresentationBatch(SessionId session) {
    if (session == 0) throw std::invalid_argument("graphics session must be valid");
    if (presentationBatchDepth_ == 0 || --presentationBatchDepth_ != 0) return;
    const bool fullFrame = presentationBatchNeedsFullFrame_;
    const Rect dirty = presentationBatchDirty_;
    presentationBatchNeedsFullFrame_ = false;
    presentationBatchDirty_ = {};
    if (fullFrame) present();
    else if (dirty.width != 0 && dirty.height != 0) presentRegion(dirty);
}

void WindowedService::clear(SessionId session) {
    clear(session, 1);
}

void WindowedService::clear(SessionId session, ChannelId channel) {
    const SurfaceKey key{session, channel};
    canvas(session, channel).clear();
    textCursors_[key] = {};
    if (channel == 0 && consoleClearCallback_) consoleClearCallback_();
    const auto id = sessionWindows_.at(key);
    presentRegion(manager_.windowState(id).screenClip);
}

void WindowedService::closeWindow(SessionId session) {
    closeWindow(session, 1);
}

void WindowedService::closeWindow(SessionId session, ChannelId channel) {
    const SurfaceKey key{session, channel};
    const auto found = sessionWindows_.find(key);
    if (found == sessionWindows_.end()) {
        textCursors_.erase(key);
        graphicsCursors_.erase(key);
        return;
    }
    const auto oldBounds = manager_.windowState(found->second).screenClip;
    manager_.close(found->second);
    sessionWindows_.erase(found);
    textCursors_.erase(key);
    graphicsCursors_.erase(key);
    if (channel == 0 && consoleBoundsCallback_) {
        const auto fallback = defaultWindowBounds_.find(channel);
        if (fallback != defaultWindowBounds_.end()) {
            const auto viewport = manager_.taskViewport(session);
            auto bounds = fallback->second;
            bounds.x = static_cast<std::int32_t>(
                static_cast<std::int64_t>(bounds.x) + viewport.originX +
                viewport.offsetX);
            bounds.y = static_cast<std::int32_t>(
                static_cast<std::int64_t>(bounds.y) + viewport.originY +
                viewport.offsetY);
            consoleBoundsCallback_(intersect(intersect(bounds,
                {viewport.originX, viewport.originY,
                 viewport.canvasWidth, viewport.canvasHeight}),
                {0, 0, manager_.screenWidth(), manager_.screenHeight()}));
        }
    }
    presentRegion(oldBounds);
}

void WindowedService::closeSession(SessionId session) {
    for (auto batch = textOutputBatches_.begin(); batch != textOutputBatches_.end();) {
        if (batch->first.session == session) batch = textOutputBatches_.erase(batch);
        else ++batch;
    }
    for (auto found = sessionWindows_.begin(); found != sessionWindows_.end();) {
        if (found->first.session != session) {
            ++found;
            continue;
        }
        frozenWindows_.push_back(found->second);
        textCursors_.erase(found->first);
        graphicsCursors_.erase(found->first);
        textFonts_.erase(found->first);
        graphicsFonts_.erase(found->first);
        found = sessionWindows_.erase(found);
    }
    for (auto found = textFonts_.begin(); found != textFonts_.end();) {
        if (found->first.session == session) found = textFonts_.erase(found);
        else ++found;
    }
    for (auto found = graphicsFonts_.begin(); found != graphicsFonts_.end();) {
        if (found->first.session == session) found = graphicsFonts_.erase(found);
        else ++found;
    }
    manager_.releaseTaskViewportIfUnused(session);
}

void WindowedService::resetWindows(SessionId session) {
    bool changed = false;
    bool consoleWindow = false;
    for (auto found = sessionWindows_.begin(); found != sessionWindows_.end();) {
        if (found->first.session != session) { ++found; continue; }
        // Keep the canvas as a frozen frame so the last picture stays visible.
        frozenWindows_.push_back(found->second);
        if (found->first.channel == 0) consoleWindow = true;
        textCursors_.erase(found->first);
        graphicsCursors_.erase(found->first);
        found = sessionWindows_.erase(found);
        changed = true;
    }
    if (consoleWindow && consoleBoundsCallback_) {
        const auto fallback = defaultWindowBounds_.find(0);
        if (fallback != defaultWindowBounds_.end()) {
            const auto viewport = manager_.taskViewport(session);
            auto bounds = fallback->second;
            bounds.x += static_cast<std::int32_t>(viewport.originX + viewport.offsetX);
            bounds.y += static_cast<std::int32_t>(viewport.originY + viewport.offsetY);
            consoleBoundsCallback_(intersect(intersect(bounds,
                {viewport.originX, viewport.originY,
                 viewport.canvasWidth, viewport.canvasHeight}),
                {0, 0, manager_.screenWidth(), manager_.screenHeight()}));
        }
    }
    if (changed) present();
}

bool WindowedService::restoreDefaultWindowGeometry(SessionId session) {
    struct Target { ChannelId channel; Rect bounds; std::uint64_t area; bool grows; };
    std::vector<Target> targets;
    const auto viewport = manager_.taskViewport(session);
    for (const auto& [key, id] : sessionWindows_) {
        if (key.session != session) continue;
        const auto fallback = defaultWindowBounds_.find(key.channel);
        const Rect bounds = fallback != defaultWindowBounds_.end() ? fallback->second :
            Rect{0, 0, std::max(1u, std::min(viewport.canvasWidth, manager_.screenWidth())),
                 std::max(1u, std::min(viewport.canvasHeight, manager_.screenHeight()))};
        const auto current = manager_.windowState(id).bounds;
        const std::uint64_t area = static_cast<std::uint64_t>(bounds.width) * bounds.height;
        targets.push_back({key.channel, bounds, area,
                           area > static_cast<std::uint64_t>(current.width) * current.height});
    }
    // Refuse before touching any window, then shrink first so growth has room.
    for (const auto& target : targets)
        if (target.grows) requireCanvasMemory(target.bounds);
    std::sort(targets.begin(), targets.end(), [](const Target& a, const Target& b) {
        return a.grows != b.grows ? !a.grows : a.channel < b.channel;
    });
    for (const auto& target : targets) {
        try {
            setWindowBounds(session, target.channel, target.bounds);
        } catch (const std::bad_alloc&) {
            throw runtime::ServiceError(runtime::ServiceErrorCode::OutOfMemory,
                                        "not enough memory to restore window #" +
                                        std::to_string(target.channel));
        }
    }
    return true;
}

void WindowedService::discardSession(SessionId session) {
    releasePaletteState(session);
    for (auto batch = textOutputBatches_.begin(); batch != textOutputBatches_.end();) {
        if (batch->first.session == session) batch = textOutputBatches_.erase(batch);
        else ++batch;
    }
    Rect dirty{};
    for (const auto& [key, id] : sessionWindows_)
        if (key.session == session)
            dirty = unite(dirty, manager_.windowState(id).screenClip);
    for (const auto id : frozenWindows_)
        if (manager_.windowState(id).owner == session)
            dirty = unite(dirty, manager_.windowState(id).screenClip);

    for (auto found = sessionWindows_.begin(); found != sessionWindows_.end();) {
        if (found->first.session == session) {
            textCursors_.erase(found->first);
            graphicsCursors_.erase(found->first);
            textFonts_.erase(found->first);
            graphicsFonts_.erase(found->first);
            found = sessionWindows_.erase(found);
        } else {
            ++found;
        }
    }
    for (auto found = textFonts_.begin(); found != textFonts_.end();) {
        if (found->first.session == session) found = textFonts_.erase(found);
        else ++found;
    }
    for (auto found = graphicsFonts_.begin(); found != graphicsFonts_.end();) {
        if (found->first.session == session) found = graphicsFonts_.erase(found);
        else ++found;
    }
    frozenWindows_.erase(std::remove_if(frozenWindows_.begin(), frozenWindows_.end(),
        [this, session](WindowId id) {
            return manager_.windowState(id).owner == session;
        }), frozenWindows_.end());
    if (frozenWindows_.empty()) std::vector<WindowId>().swap(frozenWindows_);
    manager_.closeSession(session);
    // Recompose only after releasing the canvases, so a low-memory recovery
    // path has the best chance of refreshing the physical display as well.
    presentRegion(dirty);
}

// The update mode and frame skip are display-wide; the session that switched
// them off (or set a skip) owns them, so another session's start-up GUPDATE or
// exit cleanup cannot silently turn that session's manual updates back on.
bool WindowedService::updateStateHeldByOther(SessionId session) const noexcept {
    return updateOwner_ != 0 && updateOwner_ != session;
}

void WindowedService::setUpdateMode(SessionId session, UpdateMode mode) {
    if (session == 0) throw std::invalid_argument("graphics session must be valid");
    if (updateStateHeldByOther(session)) return;
    updateMode_ = mode;
    updateOwner_ = (mode == UpdateMode::Off || frameSkip_ != 0) ? session : 0;
    if (mode != UpdateMode::Off) update(session);
}

void WindowedService::setFrameSkip(SessionId session, std::uint32_t frames) {
    if (session == 0) throw std::invalid_argument("graphics session must be valid");
    if (updateStateHeldByOther(session)) return;
    frameSkip_ = frames;
    frameSkipRemaining_ = 0;
    updateOwner_ = (frames != 0 || updateMode_ == UpdateMode::Off) ? session : 0;
}

void WindowedService::resetUpdateState(SessionId session) {
    if (session == 0) throw std::invalid_argument("graphics session must be valid");
    if (updateStateHeldByOther(session)) return;
    updateOwner_ = 0;
    updateMode_ = UpdateMode::Auto;
    frameSkip_ = 0;
    frameSkipRemaining_ = 0;
    present();
}

void WindowedService::update(SessionId session) {
    if (session == 0) throw std::invalid_argument("graphics session must be valid");
    if (skipPresentationRequest()) return;
    if (offNeedsFull_ || offDirty_.width != 0) {
        // Present only what changed since updates were switched off.
        const bool full = offNeedsFull_;
        const Rect dirty = offDirty_;
        offNeedsFull_ = false;
        offDirty_ = {};
        const auto saved = updateMode_;
        updateMode_ = UpdateMode::On;
        if (full) present();
        else presentRegion(dirty);
        updateMode_ = saved;
        return;
    }
    if (updateMode_ == UpdateMode::Off) return;
    if (coalescingEnabled() && presenter_ && presentationBatchDepth_ == 0) {
        Rect whole{0, 0, manager_.screenWidth(), manager_.screenHeight()};
        if (takeCoalescedRegion(whole)) presentRegionNow(whole);
        return;
    }
    present();
}

WindowInfo WindowedService::windowInfo(SessionId session) {
    return windowInfo(session, 1);
}

WindowInfo WindowedService::windowInfo(SessionId session, ChannelId channel) {
    const auto id = ensureWindow(session, channel);
    const auto& window = manager_.canvas(id);
    const auto state = manager_.windowState(id);
    return {window.width(), window.height(), static_cast<std::uint8_t>(window.depth()),
            window.paletteSize(), rotationDegrees_, state.bounds.x, state.bounds.y};
}

std::uint16_t WindowedService::windowPaletteSize(SessionId session, ChannelId channel) {
    return canvas(session, channel).paletteSize();
}

RgbColor WindowedService::defaultPaletteColor(std::uint16_t index) {
    if (index < basePalette.size()) return basePalette[index];
    const auto red = static_cast<std::uint8_t>((index >> 5) & 0x07);
    const auto green = static_cast<std::uint8_t>((index >> 2) & 0x07);
    const auto blue = static_cast<std::uint8_t>(index & 0x03);
    return {scale(red, 7), scale(green, 7), scale(blue, 3)};
}

RgbColor WindowedService::paletteColor(SessionId session, std::uint16_t index) {
    return paletteColor(session, 1, index);
}

RgbColor WindowedService::paletteColor(SessionId session, ChannelId channel,
                                       std::uint16_t index) {
    const auto& window = canvas(session, channel);
    if (index >= window.paletteSize()) throw std::out_of_range("palette index out of range");
    return palette_[index];
}

void WindowedService::setPaletteColors(
    SessionId session, std::uint16_t firstIndex,
    const std::vector<RgbColor>& colors) {
    if (colors.empty()) throw std::invalid_argument("palette range cannot be empty");
    if (session == 0) throw std::invalid_argument("graphics session must be valid");
    const auto paletteSize = windowInfo(session).paletteSize;
    if (firstIndex >= paletteSize || colors.size() > paletteSize - firstIndex)
        throw std::out_of_range("palette range exceeds the active palette");
    if (paletteOwner_ == 0) savedPalette_.assign(palette_.begin(), palette_.end());
    paletteOwner_ = session;
    std::copy(colors.begin(), colors.end(), palette_.begin() + firstIndex);
    presentRegion({0, 0, manager_.screenWidth(), manager_.screenHeight()});
}

void WindowedService::commitPaletteState(SessionId) {
    paletteOwner_ = 0;
    std::vector<RgbColor>().swap(savedPalette_);
}

void WindowedService::releasePaletteState(SessionId session) {
    if (paletteOwner_ == 0 || paletteOwner_ != session) return;
    std::copy(savedPalette_.begin(), savedPalette_.end(), palette_.begin());
    paletteOwner_ = 0;
    std::vector<RgbColor>().swap(savedPalette_);
    presentRegion({0, 0, manager_.screenWidth(), manager_.screenHeight()});
}

void WindowedService::setWindowBounds(SessionId session, Rect bounds) {
    setWindowBounds(session, 1, bounds);
}

void WindowedService::setWindowBounds(SessionId session, ChannelId channel, Rect bounds) {
    const SurfaceKey key{session, channel};
    const auto found = sessionWindows_.find(key);
    if (found == sessionWindows_.end()) {
        if (session == 0) throw std::invalid_argument("graphics session must be valid");
        // A completed session's last image is retained until the next session
        // draws. WINDOW creates the first canvas through this path, so reclaim
        // frozen canvases here just as ensureWindow() does for drawing commands.
        discardFrozenWindows();
        discardPresentationBuffer();
        requireCanvasMemory(bounds);
        const auto id = manager_.create(session, bounds, PixelDepth::Four);
        sessionWindows_.emplace(key, id);
        const auto state = manager_.windowState(id);
        if (channel == 0 && consoleBoundsCallback_) consoleBoundsCallback_(state.screenClip);
        presentRegion(state.screenClip);
        return;
    }
    const auto id = found->second;
    const auto oldBounds = manager_.windowState(id).screenClip;
    const auto current = manager_.windowState(id).bounds;
    if (bounds.width != current.width || bounds.height != current.height)
        discardPresentationBuffer();
    manager_.setBounds(id, bounds);
    const auto state = manager_.windowState(id);
    if (channel == 0 && consoleBoundsCallback_) consoleBoundsCallback_(state.screenClip);
    const auto newBounds = state.screenClip;
    presentRegion(unite(oldBounds, newBounds));
}

void WindowedService::setTaskViewport(SessionId session, TaskViewport viewport) {
    const auto oldViewport = manager_.taskViewport(session);
    const Rect oldScreen{oldViewport.originX, oldViewport.originY,
                         oldViewport.canvasWidth, oldViewport.canvasHeight};
    manager_.setTaskViewport(session, viewport);
    const Rect newScreen{viewport.originX, viewport.originY,
                         viewport.canvasWidth, viewport.canvasHeight};
    presentRegion(unite(intersect(oldScreen,
                                  {0, 0, manager_.screenWidth(), manager_.screenHeight()}),
                        intersect(newScreen,
                                  {0, 0, manager_.screenWidth(), manager_.screenHeight()})));
    for (const auto& [key, id] : sessionWindows_) {
        if (key.session == session && key.channel == 0 && consoleBoundsCallback_)
            consoleBoundsCallback_(manager_.windowState(id).screenClip);
    }
}

TaskViewport WindowedService::taskViewport(SessionId session) const {
    return manager_.taskViewport(session);
}

void WindowedService::setRotation(SessionId session, std::uint16_t degrees) {
    if (degrees != 0 && degrees != 90 && degrees != 180 && degrees != 270)
        throw std::invalid_argument("rotation must be 0, 90, 180, or 270 degrees");
    (void)ensureWindow(session, 1);
    const auto oldWidth = manager_.screenWidth();
    const auto oldHeight = manager_.screenHeight();
    if (!presenter_)
        throw std::runtime_error("display rotation unsupported");
    const auto display = presenter_->setRotation(degrees);
    if (display.width == 0 || display.height == 0)
        throw std::runtime_error("display presenter returned invalid dimensions");
    manager_.setScreenSize(display.width, display.height);
    for (const auto& [key, id] : sessionWindows_) {
        (void)key;
        const auto state = manager_.windowState(id);
        if (state.bounds.x == 0 && state.bounds.y == 0 &&
            state.bounds.width == oldWidth && state.bounds.height == oldHeight)
            manager_.setBounds(id, {0, 0, display.width, display.height});
    }
    rotationDegrees_ = degrees;
    presenter_->rotationApplied();
    presentIfConfigured();
}

void WindowedService::setDebugOverlayEnabled(bool enabled) {
    if (debugOverlayEnabled_ == enabled) return;
    debugOverlayEnabled_ = enabled;
    invalidateSystemRegion({0, 0, manager_.screenWidth(), 8});
}

void WindowedService::setDebugOverlayText(const std::string& text) {
    if (debugOverlayText_ == text) return;
    debugOverlayText_ = text;
    if (debugOverlayEnabled_)
        invalidateSystemRegion({0, 0, manager_.screenWidth(), 8});
}

bool WindowedService::setDebugOverlayFormat(const std::string& text, std::string& error) {
    runtime::debugbar::Format format;
    if (!runtime::debugbar::Format::parse(text, format, error)) return false;
    debugOverlayFormat_ = std::move(format);
    return true;
}

void WindowedService::setWindowPixelDepth(SessionId session, PixelDepth depth) {
    discardPresentationBuffer();
    const auto id = ensureWindow(session, 1);
    const auto dirty = manager_.windowState(id).screenClip;
    manager_.setPixelDepth(id, depth);
    presentRegion(dirty);
}

void WindowedService::setWindowVisible(SessionId session, bool visible) {
    const auto id = ensureWindow(session, 1);
    const auto dirty = manager_.windowState(id).screenClip;
    manager_.setVisible(id, visible);
    presentRegion(dirty);
}

void WindowedService::raiseWindows(SessionId session) {
    if (manager_.raiseSession(session)) presentIfConfigured();
}

void WindowedService::raiseWindow(SessionId session) {
    manager_.raise(ensureWindow(session, 1));
    presentIfConfigured();
}

bool WindowedService::tileWindows() {
    manager_.tile();
    presentIfConfigured();
    return true;
}

void WindowedService::present() {
    if (!presenter_) return;
    if (updateMode_ == UpdateMode::Off) {
        offNeedsFull_ = true;
        return;
    }
    if (presentationBatchDepth_ != 0) {
        presentationBatchNeedsFullFrame_ = true;
        presentationBatchDirty_ = {};
        return;
    }
    pendingDirty_ = {};
    offDirty_ = {};
    offNeedsFull_ = false;
    frame_.palette = palette_;
    const auto width = manager_.screenWidth();
    const auto height = manager_.screenHeight();
    if (presenter_->presentRows(
            width, height, frame_.palette,
            [this](std::uint32_t y, std::vector<ColorIndex>& row) {
                composeDisplayRow(y, row);
            })) {
        return;
    }
    frame_.width = manager_.screenWidth();
    frame_.height = manager_.screenHeight();
    manager_.composeInto(frame_.pixels);
    std::vector<ColorIndex> row;
    for (std::uint32_t y = 0; y < frame_.height; ++y) {
        composeDisplayRow(y, row);
        std::copy(row.begin(), row.end(), frame_.pixels.begin() +
                  static_cast<std::size_t>(y) * frame_.width);
    }
    presenter_->present(frame_);
}

void WindowedService::presentRegion(Rect region) {
    if (!presenter_) return;
    region = intersect(region,
        {0, 0, manager_.screenWidth(), manager_.screenHeight()});
    if (region.width == 0 || region.height == 0) return;
    if (updateMode_ == UpdateMode::Off) {
        offDirty_ = unite(offDirty_, region);
        return;
    }
    if (presentationBatchDepth_ != 0) {
        if (!presentationBatchNeedsFullFrame_)
            presentationBatchDirty_ = unite(presentationBatchDirty_, region);
        return;
    }
    if (skipPresentationRequest()) return;
    if (coalescingEnabled() && !takeCoalescedRegion(region)) return;
    presentRegionNow(region);
}

// Merges the request into the pending rectangle. Returns false while the rate
// limit defers it; otherwise region becomes the merged rectangle to present.
bool WindowedService::takeCoalescedRegion(Rect& region) {
    ++coalesceStats_.requests;
    pendingDirty_ = unite(pendingDirty_, region);
    if (coalesceClockUs_() < nextPresentAllowedUs_) {
        ++coalesceStats_.deferred;
        return false;
    }
    region = intersect(pendingDirty_,
        {0, 0, manager_.screenWidth(), manager_.screenHeight()});
    pendingDirty_ = {};
    return true;
}

void WindowedService::setPresentCoalescing(
    std::uint32_t minIntervalUs, std::uint32_t costRatio,
    std::function<std::uint64_t()> clockUs) {
    flushPendingPresentation();
    coalesceMinIntervalUs_ = minIntervalUs;
    coalesceCostRatio_ = costRatio;
    coalesceClockUs_ = std::move(clockUs);
    nextPresentAllowedUs_ = 0;
}

void WindowedService::pollPendingPresentation() {
    if (!hasPendingPresentation() || !coalescingEnabled()) return;
    if (presentationBatchDepth_ != 0) return;
    if (coalesceClockUs_() < nextPresentAllowedUs_) return;
    flushPendingPresentation();
}

void WindowedService::flushPendingPresentation() {
    if (!hasPendingPresentation()) return;
    auto region = intersect(pendingDirty_,
        {0, 0, manager_.screenWidth(), manager_.screenHeight()});
    pendingDirty_ = {};
    if (region.width == 0 || region.height == 0 || !presenter_) return;
    presentRegionNow(region);
}

void WindowedService::presentRegionNow(Rect region) {
    const auto startUs = coalescingEnabled() ? coalesceClockUs_() : 0;
    frame_.palette = palette_;
    const auto width = manager_.screenWidth();
    const auto height = manager_.screenHeight();
    const struct Finish {
        WindowedService& self; std::uint64_t startUs;
        ~Finish() {
            if (!self.coalescingEnabled()) return;
            const auto endUs = self.coalesceClockUs_();
            const auto cost = endUs - startUs;
            ++self.coalesceStats_.presented;
            self.coalesceStats_.presentUs += cost;
            self.nextPresentAllowedUs_ = endUs + std::max<std::uint64_t>(
                self.coalesceMinIntervalUs_, cost * self.coalesceCostRatio_);
        }
    } finish{*this, static_cast<std::uint64_t>(startUs)};
    if (presenter_->presentRowsRegion(width, height, frame_.palette, region,
            [this, region](std::uint32_t y, std::vector<ColorIndex>& row) {
                composeDisplayRegionRow(y,
                    static_cast<std::uint32_t>(region.x), region.width, row);
            })) return;
    present();
}

bool WindowedService::skipPresentationRequest() {
    if (frameSkipRemaining_ != 0) {
        --frameSkipRemaining_;
        return true;
    }
    frameSkipRemaining_ = frameSkip_;
    return false;
}

void WindowedService::composeDisplayRegionRow(std::uint32_t y, std::uint32_t x,
                                              std::uint32_t width,
                                              std::vector<ColorIndex>& row) const {
    manager_.composeRegionRowInto(y, x, width, row);
    if (consoleLayer_) consoleLayer_(y, x, row);
    if (uiLayer_) uiLayer_(y, x, row);
    if (!debugOverlayEnabled_ || y >= 8) return;
    std::fill(row.begin(), row.end(), static_cast<ColorIndex>(0));
    const auto glyphRow = y;
    const auto firstColumn = x / 6;
    const auto lastColumn = (x + width + 5) / 6;
    for (std::uint32_t column = firstColumn;
         column < lastColumn && column < debugOverlayText_.size(); ++column) {
        const auto glyph = classicGlyphColumns(debugOverlayText_[column]);
        const auto columnStart = column * 6;
        for (std::uint32_t glyphColumn = 0; glyphColumn < 5; ++glyphColumn) {
            if ((glyph[glyphColumn] & (1u << glyphRow)) == 0) continue;
            const auto screenX = columnStart + glyphColumn;
            if (screenX >= x && screenX < x + width)
                row[screenX - x] = 15;
        }
    }
}

void WindowedService::composeDisplayRow(std::uint32_t y,
                                        std::vector<ColorIndex>& row) const {
    composeDisplayRegionRow(y, 0, manager_.screenWidth(), row);
}

void WindowedService::invalidateSystemRegion(Rect region) {
    if (!presenter_) return;
    region = intersect(region,
        {0, 0, manager_.screenWidth(), manager_.screenHeight()});
    if (region.width == 0 || region.height == 0) return;
    presentRegion(region);
}

void WindowedService::discardPresentationBuffer() {
    std::vector<ColorIndex>().swap(frame_.pixels);
}

void WindowedService::presentIfConfigured() {
    if (!presenter_) return;
    present();
}

} // namespace ql32::graphics
