#include "ql32/interpreter.hpp"
#include "ql32/platform/linux/directory_storage.hpp"
#include "ql32/vm/scheduler.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

class TempTree {
public:
    TempTree() {
        root = std::filesystem::temp_directory_path() /
            ("ql32_include_tests_" + std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(root / "lib");
    }
    ~TempTree() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }

    void write(const std::string& name, const std::string& contents) {
        const auto path = root / name;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary);
        file << contents;
        if (!file) throw std::runtime_error("could not create include test file");
    }

    std::filesystem::path root;
};

// Two devices under one temp tree: FFS:/ -> ffs/, SDC:/ -> sdc/, and a path
// with no device lands on the default device (sdc/), as on a board with a card.
class TwoDeviceStorage : public ql32::platform::linux_host::DirectoryStorage {
public:
    using DirectoryStorage::DirectoryStorage;
    std::string readText(const std::string& path) override {
        requested.push_back(path);
        return DirectoryStorage::readText(map(path));
    }
    static std::string map(const std::string& path) {
        if (path.rfind("FFS:/", 0) == 0) return "ffs/" + path.substr(5);
        if (path.rfind("SDC:/", 0) == 0) return "sdc/" + path.substr(5);
        return "sdc/" + path;
    }
    std::vector<std::string> requested;
};

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void testNestedIncludesAndLibraryFunctions() {
    TempTree files;
    files.write("lib/math.bas",
        "INCLUDE \"support.bas\"\n"
        "DEFine FuNction Twice(value)\n"
        "  RETurn Scale(value)\n"
        "END DEFine Twice\n");
    files.write("lib/support.bas",
        "DEFine FuNction Scale(value)\n"
        "  RETurn value * 2\n"
        "END DEFine Scale\n");
    auto storage = std::make_shared<ql32::platform::linux_host::DirectoryStorage>(files.root);
    ql32::Interpreter interpreter(storage);
    std::ostringstream output;
    interpreter.executeResumable(
        "INCLUDE \"lib/math.bas\"\nPRINT Twice(21)\n", output);
    require(output.str() == "42\n",
            "nested source include did not expose its BASIC library procedures");
}

void testIncludeOnce() {
    TempTree files;
    files.write("lib/base.bas",
        "CONST KBase = 5\n"
        "DEFine FuNction Plus(value)\n"
        "  RETurn value + KBase\n"
        "END DEFine Plus\n");
    files.write("lib/a.bas", "INCLUDE \"base.bas\"\n");
    files.write("lib/b.bas", "INCLUDE \"./base.bas\"\nINCLUDE \"a.bas\"\n");
    auto storage = std::make_shared<ql32::platform::linux_host::DirectoryStorage>(files.root);
    ql32::Interpreter interpreter(storage);
    std::ostringstream output;
    interpreter.executeResumable(
        "INCLUDE \"lib/a.bas\"\nINCLUDE \"lib/b.bas\"\nINCLUDE \"lib/base.bas\"\n"
        "PRINT Plus(1)\n", output);
    require(output.str() == "6\n", "a file included from several places was expanded twice");
}

void testIncludeInNumberedProgram() {
    TempTree files;
    files.write("lib/math.bas",
        "DEFine FuNction Triple(value)\n"
        "  RETurn value * 3\n"
        "END DEFine Triple\n");
    auto storage = std::make_shared<ql32::platform::linux_host::DirectoryStorage>(files.root);
    ql32::Interpreter interpreter(storage);
    std::ostringstream output;
    interpreter.executeInteractive(
        "10 REMark shared arithmetic\n"
        "20 INCLUDE \"lib/math.bas\"\n"
        "30 PRINT Triple(14)\nRUN\n", output);
    require(output.str() == "42\n",
            "numbered BASIC program did not expand its included library at RUN");
}

void testDialogFlagsAreAvailableFromQl32Include() {
    const auto sourceRoot = std::filesystem::path(__FILE__).parent_path().parent_path();
    auto storage = std::make_shared<ql32::platform::linux_host::DirectoryStorage>(
        sourceRoot / "data");
    ql32::Interpreter interpreter(storage);
    std::ostringstream output;
    interpreter.executeResumable(
        "INCLUDE \"ql32.inc\"\n"
        "PRINT KDlgButRight;\",\";KDlgNoTitle;\",\";KDlgFillScreen;\",\";"
        "KDlgNoDrag;\",\";KDlgDensePack;\",\";KDlgHideButtons;\",\";"
        "KDlgPosTopLeft;\",\";KDlgPosTopRight;\",\";"
        "KDlgPosBottomLeft;\",\";KDlgPosBottomRight\n",
        output);
    require(output.str() == "1,2,4,8,16,32,64,128,256,512\n",
            "ql32.inc dialog option constants were missing or had incorrect values");
}

void testListFormatConstantsAreAvailableFromQl32Include() {
    const auto sourceRoot = std::filesystem::path(__FILE__).parent_path().parent_path();
    auto storage = std::make_shared<ql32::platform::linux_host::DirectoryStorage>(
        sourceRoot / "data");
    ql32::Interpreter interpreter(storage);
    std::ostringstream output;
    interpreter.executeResumable(
        "INCLUDE \"ql32.inc\"\n"
        "PRINT KListRaw;\",\";KListIndent;\",\";KListColour;\",\";KListBoth\n",
        output);
    require(output.str() == "0,1,2,3\n", "ql32.inc LIST FORMAT constants were missing or wrong");
}

void testSystemInfoConstantsAreAvailableFromQl32Include() {
    const auto sourceRoot = std::filesystem::path(__FILE__).parent_path().parent_path();
    auto storage = std::make_shared<ql32::platform::linux_host::DirectoryStorage>(
        sourceRoot / "data");
    ql32::Interpreter interpreter(storage);
    std::ostringstream output;
    interpreter.executeResumable(
        "INCLUDE \"ql32.inc\"\n"
        "PRINT KSysVersion;\",\";KSysBuild;\",\";KSysPlatform;\",\";"
        "KSysDisplay;\",\";KSysInput;\",\";KSysStorage;\",\";KSysFeatures\n"
        "PRINT KCapabilityUnknown;\",\";KCapabilityNo;\",\";KCapabilityYes\n",
        output);
    require(output.str() == "0,1,2,3,4,5,6\n-1,0,1\n",
            "system information constants were missing or had incorrect values");
}

void testIncludeSafetyAndPlacement() {
    TempTree files;
    files.write("cycle.bas", "INCLUDE \"cycle.bas\"\n");
    files.write("plain.bas", "PRINT 1\n");
    auto storage = std::make_shared<ql32::platform::linux_host::DirectoryStorage>(files.root);
    std::ostringstream output;

    bool cycleDetected = false;
    try {
        ql32::Interpreter interpreter(storage);
        interpreter.executeResumable("INCLUDE \"cycle.bas\"\n", output);
    } catch (const std::runtime_error& error) {
        cycleDetected = std::string(error.what()).find("INCLUDE cycle") != std::string::npos;
    }
    require(cycleDetected, "recursive include cycle was not reported");

    bool lateIncludeRejected = false;
    try {
        ql32::Interpreter interpreter(storage);
        interpreter.executeResumable("PRINT 1\nINCLUDE \"plain.bas\"\n", output);
    } catch (const std::runtime_error& error) {
        lateIncludeRejected = std::string(error.what()).find("before module code") !=
                              std::string::npos;
    }
    require(lateIncludeRejected, "include after executable module code was accepted");

    bool traversalRejected = false;
    try {
        ql32::Interpreter interpreter(storage);
        interpreter.executeResumable("INCLUDE \"../../escape.bas\"\n", output);
    } catch (const std::runtime_error& error) {
        traversalRejected = std::string(error.what()).find("escapes the storage root") !=
                            std::string::npos;
    }
    require(traversalRejected, "include path traversal was not rejected");
}


std::string runOnDevices(TempTree& files, const std::string& sourcePath,
                         const std::string& program, std::string* error = nullptr,
                         std::vector<std::string>* requested = nullptr) {
    auto storage = std::make_shared<TwoDeviceStorage>(files.root);
    ql32::Interpreter interpreter(storage);
    interpreter.setSourcePath(sourcePath);
    std::ostringstream output;
    try {
        interpreter.executeResumable(program, output);
    } catch (const std::runtime_error& failure) {
        if (!error) throw;
        *error = failure.what();
    }
    if (requested) *requested = storage->requested;
    return output.str();
}

void testIncludeFollowsIncludingFileDevice() {
    TempTree files;
    files.write("ffs/lib/a.bas", "INCLUDE \"b.bas\"\nDEFine FuNction A\n RETurn B() + 1\nEND DEFine A\n");
    files.write("ffs/lib/b.bas", "DEFine FuNction B\n RETurn 10\nEND DEFine B\n");
    files.write("sdc/lib/a.bas", "DEFine FuNction A\n RETurn 999\nEND DEFine A\n");
    std::vector<std::string> requested;
    require(runOnDevices(files, "FFS:/main.bas",
                         "INCLUDE \"lib/a.bas\"\nPRINT A()\n", nullptr, &requested) == "11\n",
            "FFS: program did not include from FFS:");
    require(requested.size() == 2 && requested[0] == "FFS:/lib/a.bas" &&
            requested[1] == "FFS:/lib/b.bas", "nested include left the including file's device");

    files.write("sdc/lib/b.bas", "DEFine FuNction B\n RETurn 20\nEND DEFine B\n");
    files.write("sdc/lib/a.bas", "INCLUDE \"b.bas\"\nDEFine FuNction A\n RETurn B() + 1\nEND DEFine A\n");
    require(runOnDevices(files, "SDC:/main.bas", "INCLUDE \"lib/a.bas\"\nPRINT A()\n") == "21\n",
            "SDC: program did not include from SDC:");
}

void testIncludeDefaultDeviceUnchanged() {
    TempTree files;
    files.write("sdc/lib/a.bas", "DEFine FuNction A\n RETurn 7\nEND DEFine A\n");
    std::vector<std::string> requested;
    require(runOnDevices(files, "", "INCLUDE \"lib/a.bas\"\nPRINT A()\n", nullptr, &requested) == "7\n",
            "include without a source path changed behavior");
    require(requested.size() == 1 && requested[0] == "lib/a.bas",
            "include without a source path gained a device prefix");
    requested.clear();
    require(runOnDevices(files, "main.bas", "INCLUDE \"lib/a.bas\"\nPRINT A()\n", nullptr,
                         &requested) == "7\n" && requested[0] == "lib/a.bas",
            "default-device program include changed behavior");
}

void testIncludeExplicitDevicePath() {
    TempTree files;
    files.write("sdc/x.bas", "DEFine FuNction X\n RETurn 5\nEND DEFine X\n");
    files.write("ffs/y.bas", "INCLUDE \"x.bas\"\nDEFine FuNction Y\n RETurn X() * 2\nEND DEFine Y\n");
    // y.bas includes x.bas relative to FFS:, which does not exist there.
    std::string error;
    runOnDevices(files, "FFS:/main.bas", "INCLUDE \"y.bas\"\nPRINT Y()\n", &error);
    require(!error.empty(), "relative include did not stay on FFS:");
    files.write("ffs/y.bas", "INCLUDE \"sdc:/x.bas\"\nDEFine FuNction Y\n RETurn X() * 2\nEND DEFine Y\n");
    require(runOnDevices(files, "FFS:/main.bas", "INCLUDE \"y.bas\"\nPRINT Y()\n") == "10\n",
            "device-prefixed include (lower-case device) failed");
    require(runOnDevices(files, "", "INCLUDE \"FFS:/y.bas\"\nPRINT Y()\n") == "10\n",
            "device-prefixed include from a source without a path failed");
}

void testIncludeCannotEscapeDeviceRoot() {
    TempTree files;
    files.write("sdc/outside.bas", "PRINT 1\n");
    files.write("ffs/lib/up.bas", "INCLUDE \"../../outside.bas\"\n");
    std::string error;
    runOnDevices(files, "FFS:/main.bas", "INCLUDE \"../outside.bas\"\n", &error);
    require(error.find("escapes the storage root") != std::string::npos,
            ".. escaped the including file's device root");
    error.clear();
    runOnDevices(files, "FFS:/main.bas", "INCLUDE \"lib/up.bas\"\n", &error);
    require(error.find("escapes the storage root") != std::string::npos,
            "nested .. escaped the device root");
    error.clear();
    runOnDevices(files, "", "INCLUDE \"FFS:/../outside.bas\"\n", &error);
    require(error.find("escapes the storage root") != std::string::npos,
            "device-prefixed .. escaped the device root");
    error.clear();
    runOnDevices(files, "FFS:/main.bas", "INCLUDE \"/lib/up.bas\"\n", &error);
    require(error.find("relative or start with a device name") != std::string::npos,
            "rooted include without a device was accepted");
}

void testLoadedProgramIncludesFromItsDevice() {
    TempTree files;
    files.write("ffs/prog.bas", "INCLUDE \"inc.bas\"\nPRINT Five\n");
    files.write("ffs/inc.bas", "CONST Five = 5\n");
    auto storage = std::make_shared<TwoDeviceStorage>(files.root);
    ql32::Interpreter interpreter(storage);
    std::ostringstream output;
    interpreter.executeInteractive("LOAD \"FFS:/prog.bas\"\nRUN\n", output);
    require(output.str() == "5\n", "LOAD then RUN did not include from the loaded file's device");
}

void testScheduledTaskIncludesFromItsDevice() {
    TempTree files;
    files.write("ffs/tour.bas", "INCLUDE \"inc.bas\"\nPRINT Six\n");
    files.write("ffs/inc.bas", "CONST Six = 6\n");
    auto storage = std::make_shared<TwoDeviceStorage>(files.root);
    ql32::vm::Services services;
    services.storage = storage;
    ql32::vm::SessionScheduler scheduler(std::move(services), 4096);
    std::ostringstream output;
    scheduler.launchWorker(storage->readText("FFS:/tour.bas"), output, "FFS:/tour.bas");
    for (int i = 0; i < 100 && scheduler.tick(); ++i) {}
    require(output.str() == "6\n", "TASK of an FFS: program did not include from FFS:");
}

} // namespace

int main() {
    try {
        testNestedIncludesAndLibraryFunctions();
        testIncludeInNumberedProgram();
        testDialogFlagsAreAvailableFromQl32Include();
        testSystemInfoConstantsAreAvailableFromQl32Include();
        testListFormatConstantsAreAvailableFromQl32Include();
        testIncludeOnce();
        testIncludeSafetyAndPlacement();
        testIncludeFollowsIncludingFileDevice();
        testIncludeDefaultDeviceUnchanged();
        testIncludeExplicitDevicePath();
        testIncludeCannotEscapeDeviceRoot();
        testLoadedProgramIncludesFromItsDevice();
        testScheduledTaskIncludesFromItsDevice();
    } catch (const std::exception& error) {
        std::cerr << "include test failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
