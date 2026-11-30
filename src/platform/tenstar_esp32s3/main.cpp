#include "ql32/version.hpp"
#include "ql32/platform/esp32/application_input.hpp"
#include <Arduino.h>
#include <Adafruit_ST7789.h>
#include <esp_heap_caps.h>
#include <SPIFFS.h>
#include <SPI.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <cstring>
#include <memory>
#include <ostream>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#include "capabilities.hpp"
#include "pins.hpp"
#include "ql32/graphics/windowed_service.hpp"
#ifdef QL32_HEAP_DIAGNOSTICS
#include "ql32/music/mod.hpp"
#include <esp_timer.h>
#endif
#include "ql32/vm/scheduler.hpp"
#include "ql32/runtime/file_ops.hpp"
#include "ql32/vm/tick_batch.hpp"
#include "ql32/platform/esp32/clock.hpp"
#include "ql32/platform/esp32/arduino_hardware.hpp"
#include "ql32/platform/esp32/cpu_frequency.hpp"
#include "ql32/ui/graphic_presenter.hpp"
#include "ql32/platform/esp32/memory.hpp"
#include "ql32/platform/esp32/network.hpp"
#include "ql32/platform/esp32/sd_channels.hpp"
#include "ql32/platform/esp32/sd_storage.hpp"
#include "ql32/platform/esp32/system_control.hpp"
#include "ql32/platform/esp32/monitor_transfer.hpp"
#include "ql32/platform/esp32/remote_debug_protocol.hpp"
#include "ql32/platform/esp32/serial_key_decoder.hpp"
#include "ql32/platform/tenstar_esp32s3/graphics.hpp"
#include "ql32/platform/tenstar_esp32s3/frame_presenter.hpp"
#include "ql32/platform/tenstar_esp32s3/text_console.hpp"

namespace {

SPIClass tftBus(HSPI);
ql32::platform::tenstar_esp32s3::TenstarSt7789Display display(&tftBus,
    ql32::boards::tenstar_esp32s3::tftDataCommand,
    ql32::boards::tenstar_esp32s3::tftChipSelect,
    ql32::boards::tenstar_esp32s3::tftReset);
std::shared_ptr<ql32::graphics::WindowedService> graphics;
ql32::platform::esp32::ArduinoHardware hardwareAdapter(
    &tftBus, nullptr, &Wire,
    ql32::boards::tenstar_esp32s3::i2cSda,
    ql32::boards::tenstar_esp32s3::i2cScl, 17, 18, 15, 16,
    {35, 36, 37, 7, 39, 40, 45, 42, 41});
ql32::platform::esp32::Clock boardClock;
ql32::platform::esp32::CpuFrequency boardCpuFrequency;
ql32::platform::esp32::MemoryService boardMemory;
ql32::platform::esp32::WifiNetworkService boardNetwork;
ql32::platform::esp32::SystemControl boardSystemControl;
bool spiffsSpace(std::uint64_t& total, std::uint64_t& used) {
    total = SPIFFS.totalBytes();
    used = SPIFFS.usedBytes();
    return total != 0;
}
ql32::platform::esp32::SdStorage sdStorage(SPIFFS, "FFS", spiffsSpace, "/spiffs");
ql32::platform::esp32::SdChannels sdChannels(SPIFFS, "FFS");
std::unique_ptr<ql32::platform::tenstar_esp32s3::TftTextConsole> tftConsole;
std::unique_ptr<std::ostream> basicOutput;
std::unique_ptr<ql32::vm::SessionScheduler> scheduler;
ql32::vm::TaskId replTask = 0;
std::shared_ptr<ql32::ui::QueuedService> uiService =
    std::make_shared<ql32::ui::QueuedService>();
std::shared_ptr<ql32::input::KeyRouter> applicationKeys = std::make_shared<ql32::input::KeyRouter>();
ql32::input::SerialDecoder applicationSerialDecoder;
ql32::platform::esp32::ApplicationProtocolGate applicationProtocol;
std::uint64_t applicationInputOwner = 0;

std::unique_ptr<ql32::ui::GraphicPresenter> uiPresenter;
std::unique_ptr<ql32::platform::esp32::RemoteDebugProtocol> remoteDebugger;
std::string inputLine;
std::string lastSubmittedLine;
std::string inputPrompt;
std::size_t inputCursor = 0;
ql32::platform::esp32::SerialKeyDecoder serialKeyDecoder;
int editingLineNumber = 0;
bool protocolInputLine = false;
bool serialSawCarriageReturn = false;
bool replReadyMessageShown = false;
bool replPromptShown = false;
std::uint32_t lastDebugOverlayRefresh = 0;
ql32::runtime::debugbar::CpuLoadMeter cpuLoadMeter;

void refreshDebugOverlay() {
    if (!graphics || !graphics->debugOverlayEnabled()) return;
    const std::uint32_t now = millis();
    if (static_cast<std::uint32_t>(now - lastDebugOverlayRefresh) < 1000) return;
    lastDebugOverlayRefresh = now;

    const auto heap = boardMemory.fragmentationInfo();
    ql32::runtime::debugbar::Sample sample;
    sample.freeBytes = boardMemory.freeBytes();
    sample.largestBlockBytes = heap ? heap->largestFreeBlockBytes : 0;
    sample.blockCount = heap ? heap->allocatedBlockCount : 0;
    sample.minFreeBytes = boardMemory.minimumFreeBytes().value_or(0);
    sample.focusedTaskNumber = scheduler ? scheduler->focusedTaskNumber() : 0;
    sample.taskCount = scheduler ? scheduler->activeTaskCount() : 0;
    sample.uptimeSeconds = now / 1000;
    const auto timestamp = boardClock.unixTimeSeconds();
    std::tm parts{};
    const std::time_t value = timestamp ? static_cast<std::time_t>(*timestamp) : 0;
    if (timestamp && gmtime_r(&value, &parts))
        sample.secondsOfDay = static_cast<std::uint32_t>(
            parts.tm_hour * 3600 + parts.tm_min * 60 + parts.tm_sec);
    sample.musicTaskNumber = scheduler ? scheduler->musicTaskNumber() : 0;
    sample.cpuLoadPercent = cpuLoadMeter.sample(micros());
    const auto disk = ql32::runtime::fileops::activity();
    sample.diskActiveJobs = disk.activeJobs;
    sample.diskCompleted = disk.completed;
    sample.diskTotal = disk.total;
    graphics->setDebugOverlayText(graphics->debugOverlayFormat().render(sample));
}

ql32::runtime::YModemSource screenCaptureSource() {
    const auto width = graphics->windowManager().screenWidth();
    const auto height = graphics->windowManager().screenHeight();
    constexpr std::uint32_t paletteEntries = 256;
    constexpr std::uint32_t headerSize = 14 + 40 + paletteEntries * 4;
    const std::uint32_t rowBytes = (width + 3) & ~3u;
    const std::uint32_t imageSize = rowBytes * height;
    std::array<std::uint8_t, headerSize> bitmapHeader{};
    const auto put16 = [&bitmapHeader](std::size_t at, std::uint16_t value) {
        bitmapHeader[at] = static_cast<std::uint8_t>(value);
        bitmapHeader[at + 1] = static_cast<std::uint8_t>(value >> 8);
    };
    const auto put32 = [&bitmapHeader](std::size_t at, std::uint32_t value) {
        for (unsigned byte = 0; byte < 4; ++byte)
            bitmapHeader[at + byte] = static_cast<std::uint8_t>(value >> (byte * 8));
    };
    bitmapHeader[0] = 'B';
    bitmapHeader[1] = 'M';
    put32(2, headerSize + imageSize);
    put32(10, headerSize);
    put32(14, 40);
    put32(18, width);
    put32(22, height); // positive height stores rows bottom-to-top
    put16(26, 1);
    put16(28, 8);
    put32(34, imageSize);
    put32(38, 2835);
    put32(42, 2835);
    put32(46, paletteEntries);
    put32(50, paletteEntries);
    for (std::uint32_t index = 0; index < paletteEntries; ++index) {
        const auto color = ql32::graphics::WindowedService::defaultPaletteColor(index);
        const auto at = static_cast<std::size_t>(54 + index * 4);
        bitmapHeader[at] = color.blue;
        bitmapHeader[at + 1] = color.green;
        bitmapHeader[at + 2] = color.red;
    }
    const std::string header(reinterpret_cast<const char*>(bitmapHeader.data()),
                             bitmapHeader.size());

    ql32::runtime::YModemSource source;
    source.filename = "ql32-screen.bmp";
    source.size = header.size() + imageSize;
    source.read = [header, width, height, rowBytes, imageSize,
                   indexedRow = std::vector<ql32::graphics::ColorIndex>{}](
                      std::uint64_t offset, std::uint8_t* destination,
                      std::size_t count) mutable {
        constexpr std::size_t maxRowBytes = 320;
        std::array<std::uint8_t, maxRowBytes> packedRow{};
        std::size_t written = 0;
        while (written < count) {
            if (offset < header.size()) {
                const auto start = static_cast<std::size_t>(offset);
                const auto part = std::min(count - written, header.size() - start);
                std::memcpy(destination + written, header.data() + start, part);
                offset += part;
                written += part;
                continue;
            }

            const std::uint64_t bodyOffset = offset - header.size();
            if (bodyOffset >= imageSize)
                throw std::out_of_range("screen capture read exceeds BMP image size");
            const auto bitmapRow = static_cast<std::uint32_t>(bodyOffset / rowBytes);
            const auto y = height - 1 - bitmapRow;
            const auto firstByte = static_cast<std::size_t>(bodyOffset % rowBytes);
            graphics->composeDisplayRow(y, indexedRow);
            std::copy(indexedRow.begin(), indexedRow.end(), packedRow.begin());
            const auto available = static_cast<std::size_t>(rowBytes) - firstByte;
            const auto part = std::min(count - written, available);
            std::memcpy(destination + written, packedRow.data() + firstByte, part);
            offset += part;
            written += part;
        }
    };
    return source;
}

void appendInputCharacter(char character) {
    if (inputLine.size() >= 1024) return;
    if (inputLine.empty() && character == '@') protocolInputLine = true;
    const bool atEnd = inputCursor == inputLine.size();
    inputLine.insert(inputCursor, 1, character);
    ++inputCursor;
    if (!protocolInputLine) {
        if (atEnd) Serial.write(static_cast<std::uint8_t>(character));
        else {
            Serial.print("\r");
            Serial.print(inputPrompt.c_str());
            Serial.print(inputLine.c_str());
            const auto suffix = inputLine.size() - inputCursor;
            for (std::size_t i = 0; i < suffix; ++i) Serial.write('\b');
        }
    }
}

void eraseInputCharacter() {
    if (inputCursor == 0) return;
    const bool atEnd = inputCursor == inputLine.size();
    const auto oldLength = inputLine.size();
    inputLine.erase(inputCursor - 1, 1);
    --inputCursor;
    if (!protocolInputLine) {
        if (atEnd) Serial.print("\b \b");
        else {
            Serial.print("\r");
            Serial.print(inputPrompt.c_str());
            Serial.print(inputLine.c_str());
            const auto erased = oldLength - inputLine.size();
            for (std::size_t i = 0; i < erased; ++i) Serial.write(' ');
            const auto backspaces = inputLine.size() - inputCursor + erased;
            for (std::size_t i = 0; i < backspaces; ++i) Serial.write('\b');
        }
    }
}

void deleteInputCharacter() {
    if (inputCursor >= inputLine.size()) return;
    const auto oldLength = inputLine.size();
    inputLine.erase(inputCursor, 1);
    Serial.print("\r");
    Serial.print(inputPrompt.c_str());
    Serial.print(inputLine.c_str());
    const auto erased = oldLength - inputLine.size();
    for (std::size_t i = 0; i < erased; ++i) Serial.write(' ');
    const auto backspaces = inputLine.size() - inputCursor + erased;
    for (std::size_t i = 0; i < backspaces; ++i) Serial.write('\b');
}

void redrawInputCursor() {
    if (protocolInputLine) return;
    Serial.print("\r");
    Serial.print(inputPrompt.c_str());
    Serial.print(inputLine.c_str());
    const auto suffix = inputLine.size() - inputCursor;
    for (std::size_t i = 0; i < suffix; ++i) Serial.write('\b');
}

#ifdef QL32_HEAP_DIAGNOSTICS
void printModHeap(const char* phase) {
    constexpr auto internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    constexpr auto external = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    Serial.printf("MODPROFILE heap %s internal_free=%u internal_largest=%u psram_free=%u psram_largest=%u\n",
        phase, static_cast<unsigned>(heap_caps_get_free_size(internal)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(internal)),
        static_cast<unsigned>(heap_caps_get_free_size(external)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(external)));
}

void profileMod(const std::string& path) {
    using ql32::music::ModSource;
    printModHeap("before");
    try {
        if (!psramFound()) throw std::runtime_error("PSRAM unavailable");
        if (path.compare(0, 5, "FFS:/") != 0)
            throw std::runtime_error("expected FFS:/path.mod");
        auto storage = sdStorage.openRead(path);
        const auto size = storage->size();
        if (size < ModSource::HeaderBytes || size > ModSource::MaximumFileBytes)
            throw std::runtime_error("MOD file is empty, too small, or exceeds the 512 KiB limit");

        ModSource::File file(static_cast<std::uint8_t*>(
            heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)),
            [](std::uint8_t* bytes) { heap_caps_free(bytes); });
        if (!file) throw std::runtime_error("unable to allocate MOD in PSRAM");
        for (std::size_t offset = 0; offset < size;) {
            const auto chunk = std::min<std::size_t>(4096, size - offset);
            const auto received = storage->readAt(offset, file.get() + offset, chunk);
            if (!received) throw std::runtime_error("short MOD read");
            offset += received;
        }
        storage.reset();

        ModSource source(std::move(file), size);
        printModHeap("loaded");
        std::array<std::int16_t, 256> pcm{};
        unsigned blocks = 0;
        std::uint32_t checksum = 0;
        std::int64_t totalUs = 0;
        std::int64_t worstUs = 0;
        while (blocks < 256 && source.playing()) {
            const auto start = esp_timer_get_time();
            source.render(pcm.data(), pcm.size());
            const auto elapsed = esp_timer_get_time() - start;
            totalUs += elapsed;
            worstUs = std::max(worstUs, elapsed);
            for (const auto sample : pcm) checksum += static_cast<std::uint16_t>(sample);
            ++blocks;
        }
        Serial.printf("MODPROFILE bytes=%u blocks=%u total_us=%lld worst_block_us=%lld pcm_sum=%lu finished=%u\n",
            static_cast<unsigned>(size), blocks, static_cast<long long>(totalUs),
            static_cast<long long>(worstUs), static_cast<unsigned long>(checksum),
            static_cast<unsigned>(!source.playing()));
    } catch (const std::exception& error) {
        Serial.printf("MODPROFILE error %s\n", error.what());
    }
    printModHeap("released");
}
#endif

void submitInputLine() {
    const bool isProtocolRequest = protocolInputLine;
    if (inputLine.empty() && editingLineNumber > 0)
        inputLine = std::to_string(editingLineNumber);
    if (!isProtocolRequest && !inputLine.empty() &&
        (!uiPresenter || !uiPresenter->active()))
        lastSubmittedLine = inputLine;
    Serial.println();
    if (inputLine == "@SCREEN" &&
        ql32::platform::esp32::handleMonitorTransferCommand(
            "SCREEN", sdStorage, sdChannels, Serial,
            [] { return screenCaptureSource(); })) {
    } else if (remoteDebugger && remoteDebugger->handles(inputLine)) {
        remoteDebugger->handle(inputLine, *scheduler, sdStorage, *basicOutput,
            [](std::string_view bytes) {
                Serial.write(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
                Serial.flush();
            });
    } else if (uiPresenter && uiPresenter->active()) {
        (void)uiPresenter->consumeLine(inputLine);
    } else if (ql32::platform::esp32::handleMonitorTransferCommand(
                   inputLine, sdStorage, sdChannels, Serial,
                   [] { return screenCaptureSource(); })) {
#ifdef QL32_HEAP_DIAGNOSTICS
    } else if (inputLine.compare(0, 11, "MODPROFILE ") == 0) {
        profileMod(inputLine.substr(11));
#endif
    } else if (scheduler && !inputLine.empty() &&
               !scheduler->submit(scheduler->focusedTask(), inputLine + "\n")) {
        Serial.println("BASIC session is busy");
    }
    inputLine.clear();
    inputCursor = 0;
    inputPrompt.clear();
    serialKeyDecoder.reset();
    editingLineNumber = 0;
    protocolInputLine = false;
    if (!isProtocolRequest) replPromptShown = false;
}

void refreshApplicationInput() {
    const auto owner = scheduler && (!uiPresenter || !uiPresenter->active()) ? scheduler->keyInputSession() : 0;
    const bool ownerChanged = applicationInputOwner != owner;
    applicationInputOwner = owner;
    const bool routeChanged = applicationKeys->focus(owner);
    if (ownerChanged || routeChanged) { applicationSerialDecoder.reset(); applicationProtocol.reset(); }
    applicationProtocol.flush(millis(), applicationSerialDecoder, *applicationKeys);
    if (const auto event = applicationSerialDecoder.flush(millis())) applicationKeys->publish(*event);
}

void receiveSerialCharacter(char character) {
    refreshApplicationInput();
    if (character == '\n' && serialSawCarriageReturn) {
        serialSawCarriageReturn = false;
        return;
    }
    if (applicationInputOwner && !protocolInputLine) {
        serialSawCarriageReturn = false;
        applicationProtocol.feed(static_cast<unsigned char>(character), millis(), applicationSerialDecoder,
            *applicationKeys, [](std::string_view prefix) { for (char byte : prefix) appendInputCharacter(byte); });
        return;
    }
    if (uiPresenter && uiPresenter->graphicActive() && !protocolInputLine) {
        if (character == '@' && inputLine.empty()) {
            protocolInputLine = true;
            appendInputCharacter(character);
            return;
        }
        serialSawCarriageReturn = character == '\r';
        uiPresenter->handleSerialByte(character, millis());
        return;
    }
    if (character == '\r' || character == '\n') {
        serialSawCarriageReturn = character == '\r';
        submitInputLine();
        return;
    }
    serialSawCarriageReturn = false;
    if (protocolInputLine) {
        if (character == '\b' || character == 127) eraseInputCharacter();
        else if ((character >= 32 && character <= 126) || character == '\t')
            appendInputCharacter(character);
        return;
    }
    const auto key = serialKeyDecoder.feed(character);
    if (!key) return;
    switch (key->key) {
    case ql32::platform::esp32::SerialKey::Character:
        appendInputCharacter(key->character);
        break;
    case ql32::platform::esp32::SerialKey::Backspace:
        eraseInputCharacter();
        break;
    case ql32::platform::esp32::SerialKey::Delete:
        deleteInputCharacter();
        break;
    case ql32::platform::esp32::SerialKey::Up:
        if (inputLine.empty() && !lastSubmittedLine.empty()) {
            inputLine = lastSubmittedLine;
            inputCursor = inputLine.size();
            Serial.print(inputLine.c_str());
        }
        break;
    case ql32::platform::esp32::SerialKey::Down:
        break;
    case ql32::platform::esp32::SerialKey::Left:
        if (inputCursor > 0) { --inputCursor; Serial.write('\b'); }
        break;
    case ql32::platform::esp32::SerialKey::Right:
        if (inputCursor < inputLine.size()) {
            Serial.write(static_cast<std::uint8_t>(inputLine[inputCursor++]));
        }
        break;
    case ql32::platform::esp32::SerialKey::Home:
        inputCursor = 0;
        redrawInputCursor();
        break;
    case ql32::platform::esp32::SerialKey::End:
        inputCursor = inputLine.size();
        redrawInputCursor();
        break;
    case ql32::platform::esp32::SerialKey::Enter:
        submitInputLine();
        break;
    }
}

bool acceptsInput() {
    if (uiPresenter && uiPresenter->active()) return true;
    if (!scheduler) return false;
    const auto status = scheduler->taskStatus(scheduler->focusedTask());
    return status && *status == ql32::vm::TaskStatus::WaitingInput;
}

// Slices run back to back for up to this long per loop() pass; the loop only sleeps when idle.
constexpr std::uint64_t kSchedulerBatchMicros = 6000;
bool schedulerRanSlice = false;

void advanceScheduler() {
    if (!scheduler) return;
    const auto batchStart = static_cast<std::uint64_t>(micros());
    schedulerRanSlice = ql32::vm::tickBatch(*scheduler, kSchedulerBatchMicros,
        [] { return static_cast<std::uint64_t>(micros()); });
    if (schedulerRanSlice) cpuLoadMeter.addBusy(static_cast<std::uint64_t>(micros()) - batchStart);
    refreshDebugOverlay();
    if (uiPresenter) uiPresenter->refresh();


    scheduler->visitTaskErrors([](ql32::vm::TaskId id, const char* error, void* context) {
        Serial.printf("BASIC session %llu VM error: %s\n",
                      static_cast<unsigned long long>(id), error);
        if (auto* output = static_cast<std::ostream*>(context))
            *output << "BASIC session " << id << " VM error: " << error << '\n';
    }, basicOutput.get());

    const bool sessionWaitingForUi = scheduler->hasWaitingUiTask();
    if (uiPresenter && !uiPresenter->active() && !uiPresenter->beginNext() &&
        sessionWaitingForUi)
        Serial.println("suspended session has no queued UI request");

    refreshApplicationInput();

    const auto focused = scheduler->focusedTask();
    const auto status = scheduler->taskStatus(focused);
    if (!status) return;
    if (*status == ql32::vm::TaskStatus::WaitingInput &&
        (!uiPresenter || !uiPresenter->active())) {
        if (!replReadyMessageShown) {
            Serial.println("BASIC REPL ready (USB serial)");
            replReadyMessageShown = true;
        }
        if (!replPromptShown) {
            const auto edit = scheduler->takePendingLineEdit(focused);
            if (edit) {
                inputLine = std::move(edit->text);
                inputCursor = inputLine.size();
                editingLineNumber = edit->lineNumber;
            }
            if (focused == replTask) inputPrompt = "> ";
            else {
                char prompt[32];
                std::snprintf(prompt, sizeof(prompt), "task %llu> ",
                    static_cast<unsigned long long>(focused));
                inputPrompt = prompt;
            }
            Serial.print(inputPrompt.c_str());
            if (edit) Serial.print(inputLine.c_str());
            // Native USB CDC holds a short TX tail until the next write or
            // frame; flush so the prompt is not delayed until the next command.
            Serial.flush();
            replPromptShown = true;
        }
    } else {
        replPromptShown = false;
    }
}

} // namespace

void setup() {
    uiService->setKeyInput(applicationKeys);
    Serial.begin(115200);
    // USB CDC's Arduino default RX queue is 256 bytes. A YMODEM STX frame is
    // 1029 bytes, so an unpaced host write can overflow that queue before the
    // monitor transfer loop consumes the frame. Keep one complete frame plus
    // headroom buffered on the Tenstar USB REPL.
    constexpr std::size_t kUsbCdcRxBufferBytes = 2048;
    if (Serial.setRxBufferSize(kUsbCdcRxBufferBytes) < kUsbCdcRxBufferBytes)
        Serial.println("Warning: USB CDC RX buffer could not be enlarged");
    if (!boardMemory.initializeEmergencyReserve(
            ql32::platform::esp32::defaultEmergencyReserveBytes)) {
        Serial.println("Fatal: unable to reserve memory for recovery operations");
        return;
    }

    if (!ql32::boards::tenstar_esp32s3::capabilities().valid()) {
        Serial.println("QL/32 Tenstar ESP32-S3 capability profile invalid");
        return;
    }

    pinMode(ql32::boards::tenstar_esp32s3::tftBacklight, OUTPUT);
    digitalWrite(ql32::boards::tenstar_esp32s3::tftBacklight, HIGH);
    tftBus.begin(ql32::boards::tenstar_esp32s3::tftSck,
                 ql32::boards::tenstar_esp32s3::tftMiso,
                 ql32::boards::tenstar_esp32s3::tftMosi,
                 ql32::boards::tenstar_esp32s3::tftChipSelect);
    display.beginTenstar();
    display.fillScreen(ST77XX_BLACK);
    tftConsole = std::make_unique<ql32::platform::tenstar_esp32s3::TftTextConsole>(display);
    basicOutput = std::make_unique<std::ostream>(tftConsole.get());
    auto framePresenter = std::make_shared<ql32::platform::tenstar_esp32s3::St7789FramePresenter>(
        display,
        [](ql32::graphics::Rect region) {
            if (tftConsole) tftConsole->restoreOverlay(region);
        },
        [] { if (tftConsole) tftConsole->reconfigure(); });
    // LEDC channel 7 at 5 kHz, 8-bit; audio does not use LEDC.
    ledcSetup(7, 5000, 8);
    ledcAttachPin(ql32::boards::tenstar_esp32s3::tftBacklight, 7);
    framePresenter->beginBacklight([](std::uint8_t level) { ledcWrite(7, level); });
    graphics = std::make_shared<ql32::graphics::WindowedService>(
        display.width(), display.height(), framePresenter);
    graphics->setCanvasResizeObserver(
        [](ql32::graphics::CanvasResizePhase phase, std::size_t oldBytes,
           std::size_t newBytes) {
            const char* phaseName = "unknown";
            switch (phase) {
            case ql32::graphics::CanvasResizePhase::BeforeAllocation:
                phaseName = "before-allocation";
                break;
            case ql32::graphics::CanvasResizePhase::BothBuffersLive:
                phaseName = "both-buffers-live";
                break;
            case ql32::graphics::CanvasResizePhase::AfterSwap:
                phaseName = "after-swap";
                break;
            }
            // Capture heap values before serial output so logging cannot skew
            // the reported checkpoint.
            const auto freeBytes = heap_caps_get_free_size(MALLOC_CAP_8BIT);
            const auto largestBlock = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
            const auto liveWindows = graphics ? graphics->windowManager().size() : 0;
            Serial.printf("CANVAS_HEAP|%s|%u|%u|%u|%u|%u\n", phaseName,
                          static_cast<unsigned>(oldBytes),
                          static_cast<unsigned>(newBytes),
                          static_cast<unsigned>(freeBytes),
                          static_cast<unsigned>(largestBlock),
                          static_cast<unsigned>(liveWindows));
        });
    graphics->setDefaultWindowBounds(0, {
        0, std::max<std::int32_t>(0, static_cast<std::int32_t>(display.height()) - 40),
        static_cast<std::uint32_t>(display.width()),
        static_cast<std::uint32_t>(std::min<std::int32_t>(40, display.height()))});
    // Keep the default graphics window clear of the console strip so centred output stays visible.
    if (display.height() > 40)
        graphics->setDefaultWindowBounds(1, {0, 0, static_cast<std::uint32_t>(display.width()),
                                              static_cast<std::uint32_t>(display.height() - 40)});
    graphics->setConsoleBoundsCallback([](ql32::graphics::Rect bounds) {
        if (tftConsole) tftConsole->setBounds(bounds);
    });
    graphics->setConsoleColorsCallback([](ql32::graphics::ColorIndex ink,
                                          ql32::graphics::ColorIndex paper) {
        if (tftConsole) tftConsole->setColors(ink, paper);
    });
    graphics->setConsoleClearCallback([] {
        if (tftConsole) tftConsole->clear();
    });
    graphics->setConsoleTextPositionCallback([](std::uint32_t row,
                                                 std::uint32_t column) {
        if (tftConsole) tftConsole->setTextPosition(row, column);
    });

    const bool storageReady = SPIFFS.begin(true);
    if (storageReady && !SPIFFS.exists("/supervisor"))
        (void)SPIFFS.mkdir("/supervisor");

    Serial.println("QL/32 Tenstar ESP32-S3 ready, version " QL32_VERSION_STRING QL32_VERSION_FEATURES);
    Serial.printf("Uptime ms: %llu\n",
                  static_cast<unsigned long long>(boardClock.monotonicMilliseconds()));
    const auto wallTime = boardClock.unixTimeSeconds();
    if (wallTime)
        Serial.printf("Unix time: %lld\n", static_cast<long long>(*wallTime));
    else
        Serial.println("Wall clock unsynchronized");
    Serial.println(storageReady ? "Storage ready" : "Storage unavailable");

    std::string startupProgram;
    if (storageReady) {
        if (SPIFFS.exists("/startup.bas")) {
            try {
                startupProgram = sdStorage.readText("startup.bas");
                Serial.println("Running FFS:/startup.bas");
            } catch (const ql32::runtime::ServiceError& error) {
                Serial.printf("Storage startup read error: %s\n", error.what());
                return;
            }
        } else {
            Serial.println("FFS:/startup.bas not found; starting with a clear display");
        }
    }

    // Boot order: factory values, then ql32.cfg (DEFAULTS ALL reads it), then startup.bas.
    if (storageReady && SPIFFS.exists("/ql32.cfg")) {
        startupProgram.insert(0, "DEFAULTS ALL\n");
        Serial.println("Applying ql32.cfg display defaults");
    }

    ql32::vm::Services services;
    {
        ql32::runtime::SystemInfoProfile profile;
        profile.values = {QL32_VERSION_STRING, "unknown", "tenstar_ts_esp32s3_st7789",
                          "st7789-tft 240x135 rgb565", "serial", "ffs",
                          "tft,psram,network,wifi"};
        profile.capabilities = {{"display", true}, {"display.backlight", true}, {"input", true},
                                {"storage", true}, {"audio", false}, {"sdc", false},
                                {"network", true},
                                {"wifi", true}, {"ps2", false}, {"serial", true},
                                {"sd", false}, {"ffs", true}, {"psram", true},
                                {"spi", true}, {"i2c", true}, {"gpio", true},
                                {"adc", true}, {"timer", true}, {"touch", false},
                                {"buttons", false}, {"usb-hid", false}};
        profile.properties = {{"display.width", 240}, {"display.height", 135},
                              {"display.depth", 16}};
        services.systemInfo = std::make_shared<ql32::runtime::StaticSystemInfoService>(
            std::move(profile));
    }
    services.storage = std::shared_ptr<ql32::runtime::StorageService>(
        &sdStorage, [](ql32::runtime::StorageService*) {});
    auto fileChannels = std::shared_ptr<ql32::runtime::ChannelService>(
        &sdChannels, [](ql32::runtime::ChannelService*) {});
    services.channels = std::make_shared<ql32::runtime::ChannelRegistry>(
        std::move(fileChannels), [](std::string_view bytes) {
            Serial.write(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
        }, std::shared_ptr<ql32::runtime::HardwareChannelService>(
            &hardwareAdapter, [](ql32::runtime::HardwareChannelService*) {}));
    services.ui = uiService;
    services.graphics = std::static_pointer_cast<ql32::graphics::Service>(graphics);
    services.network = std::shared_ptr<ql32::runtime::NetworkService>(
        &boardNetwork, [](ql32::runtime::NetworkService*) {});
    services.systemControl = std::shared_ptr<ql32::runtime::SystemControlService>(
        &boardSystemControl, [](ql32::runtime::SystemControlService*) {});
    services.memory = std::shared_ptr<ql32::runtime::MemoryService>(
        &boardMemory, [](ql32::runtime::MemoryService*) {});
    services.cpuFrequency = std::shared_ptr<ql32::runtime::CpuFrequencyService>(
        &boardCpuFrequency, [](ql32::runtime::CpuFrequencyService*) {});
    services.clock = std::shared_ptr<ql32::runtime::ClockService>(
        &boardClock, [](ql32::runtime::ClockService*) {});
    graphics->setConsoleLayer([](std::uint32_t y, std::uint32_t x,
                                 std::vector<ql32::graphics::ColorIndex>& row) {
        if (tftConsole) tftConsole->composePaletteRegionRow(y, x, row);
    });
    tftConsole->setInvalidateCallback([](ql32::graphics::Rect region) {
        graphics->invalidateSystemRegion(region);
    });
    uiPresenter = std::make_unique<ql32::ui::GraphicPresenter>(uiService, graphics);
    scheduler = std::make_unique<ql32::vm::SessionScheduler>(std::move(services), 128);
    ql32::platform::esp32::RemoteDebugCapabilities remoteCapabilities;
    remoteCapabilities.board = "TENSTAR-ESP32-S3";
    remoteCapabilities.storageRoots = {"FFS:/"};
    remoteCapabilities.screenCapture = true;
    remoteDebugger = std::make_unique<ql32::platform::esp32::RemoteDebugProtocol>(
        std::move(remoteCapabilities));
    replTask = scheduler->launchInteractive(*basicOutput, std::move(startupProgram));
}

void loop() {
    while (Serial.available() > 0) {
        // The PC debugger must be able to control a paused worker even while
        // the focused BASIC task is running or waiting for a UI response.
        if (!applicationInputOwner && !acceptsInput() && !protocolInputLine && Serial.peek() != '@') break;
        receiveSerialCharacter(static_cast<char>(Serial.read()));
    }
    if (uiPresenter) uiPresenter->flushSerialEscape(millis());
    advanceScheduler();
    // Sleep only when nothing ran, and at least every 32 ms so lower-priority tasks and the idle task get time.
    static std::uint32_t lastSleepMs = 0;
    const auto nowMs = millis();
    if (!schedulerRanSlice || nowMs - lastSleepMs >= 32) {
        lastSleepMs = nowMs;
        delay(1);
    } else {
        yield();
    }
}
