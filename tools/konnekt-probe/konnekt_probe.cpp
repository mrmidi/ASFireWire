// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2027 ASFireWire Project
//
// konnekt-probe - read and write TC Electronic Desktop Konnekt 6 controls on
// macOS 10.14 and older, where Apple's IOFireWireLib is still available.
//
// It exists to check the Konnekt register table used by the ASFireWire control
// module (ASFWDriver/Audio/Protocols/DICE/TCElectronic/TcKonnektDesktop6.hpp)
// against real hardware, and to capture registers the Linux reference does not
// map yet (the M40 reverb). The field table below mirrors that header.
//
// Build (Command Line Tools are enough, no Xcode project needed):
//   clang++ -std=c++17 -O2 -framework IOKit -framework CoreFoundation
//           konnekt_probe.cpp -o konnekt-probe   (one line)
//
// "konnekt-probe panel" starts a small control panel in the browser
// (http://127.0.0.1:8765), laid out like the TC Near pages.

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/firewire/IOFireWireLib.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

constexpr uint32_t kTcVendorId = 0x000166;   // OUI_TCELECTRONIC (Linux dice.c)
constexpr uint32_t kDesktop6ModelId = 0x000024;
constexpr uint64_t kDiceBase = 0xffffe0000000ULL;
constexpr uint32_t kKonnektBase = 0x00a01000;
constexpr uint32_t kMaxFrame = 512;

// ---------------------------------------------------------------------------
// Register table (mirror of TcKonnektDesktop6.hpp)
// ---------------------------------------------------------------------------

struct Segment { const char* name; uint32_t offset; uint32_t size; };
const Segment kSegments[] = {
    {"hardware-state", 0x0008, 144},
    {"configuration", 0x0098, 32},
    {"mixer-state", 0x00b8, 688},
    {"hardware-panel", 0x2008, 64},
    {"hardware-meter", 0x20e4, 92},
};
enum { HwState, Config, Mixer, Panel, Meter };

enum class Codec { Bool, BitFlag, Scalar, EnumIndex, EnumValue };
struct Choice { uint32_t raw; const char* name; };

struct Field {
    const char* group;
    const char* name;
    int segment;
    uint32_t offset;
    Codec codec;
    bool readOnly;
    uint32_t mask;
    int32_t rawMin, rawMax;
    double vMin, vMax;
    const char* unit;
    std::vector<Choice> choices;
    uint32_t fallback;
};

const std::vector<Choice> kScenes{{0, "Mic + Inst"}, {1, "Inst + Inst"}, {2, "Stereo In"}};
const std::vector<Choice> kMeterTargets{{0, "Input"}, {1, "Pre"}, {2, "Post"}};
const std::vector<Choice> kHpSources{{0x0b, "Main Mix"}, {0x05, "DAW (FireWire 3+4)"}};
const std::vector<Choice> kRates{{1, "44.1 kHz"}, {2, "48 kHz"}, {3, "88.2 kHz"}, {4, "96 kHz"}};
const std::vector<Choice> kLed{{0, "Off"}, {1, "On"}, {2, "Blink Slow"}, {3, "Blink Fast"}};

Field Level(const char* g, const char* n, uint32_t off) {
    return {g, n, Mixer, off, Codec::Scalar, false, 0, -1000, 0, -100.0, 0.0, "dB", {}, 0};
}
Field Pan(const char* g, const char* n, uint32_t off) {
    return {g, n, Mixer, off, Codec::Scalar, false, 0, -50, 50, -50.0, 50.0, "", {}, 0};
}
Field Flag(const char* g, const char* n, int seg, uint32_t off) {
    return {g, n, seg, off, Codec::Bool, false, 0, 0, 0, 0, 0, "", {}, 0};
}

const std::vector<Field>& Fields() {
    static const std::vector<Field> fields{
        {"Mixer / Control Panel", "Scene", HwState, 20, Codec::EnumIndex, false, 0, 0, 0, 0, 0, "", kScenes, 0},
        Level("Mixer / Channel Strip 1", "Mic 1 Level", 12),
        Pan("Mixer / Channel Strip 1", "Mic 1 Pan", 16),
        Level("Mixer / Channel Strip 1", "Mic 1 Send", 20),
        Flag("Mixer / Channel Strip 1", "Mic 1 48V", HwState, 52),
        Flag("Mixer / Channel Strip 1", "Mic 1 Boost", HwState, 56),
        Level("Mixer / Channel Strip 1", "Inst 1 Level", 228),
        Pan("Mixer / Channel Strip 1", "Inst 1 Pan", 232),
        Level("Mixer / Channel Strip 1", "Inst 1 Send", 236),
        Level("Mixer / Channel Strip 2", "Inst 2 Level", 28),
        Pan("Mixer / Channel Strip 2", "Inst 2 Pan", 32),
        Level("Mixer / Channel Strip 2", "Inst 2 Send", 36),
        Level("Mixer / Channel Strip 2", "Inst 2 Level (Inst + Inst)", 244),
        Pan("Mixer / Channel Strip 2", "Inst 2 Pan (Inst + Inst)", 248),
        Level("Mixer / Channel Strip 2", "Inst 2 Send (Inst + Inst)", 252),
        Level("Mixer / Stereo In", "Stereo In Level", 444),
        Pan("Mixer / Stereo In", "Stereo In Balance", 448),
        Level("Mixer / Stereo In", "Stereo In Send", 452),
        Flag("Mixer / Reverb Panel", "Reverb LED", Panel, 16),
        Flag("Setup / Output", "Speaker Dim", HwState, 12),
        {"Setup / Output", "Speaker Dim Level", HwState, 16, Codec::Scalar, false, 0, -1000, -60, -100.0, -6.0, "dB", {}, 0},
        Flag("Setup / Output", "Main Output Mono", HwState, 4),
        {"Setup / Output", "Meter Source", HwState, 0, Codec::EnumIndex, false, 0, 0, 0, 0, 0, "", kMeterTargets, 0},
        {"Setup / Headphones", "Headphone Source", Mixer, 648, Codec::EnumValue, false, 0, 0, 0, 0, 0, "", kHpSources, 0x0b},
        Flag("Setup / Headphones", "Big Knob Controls Headphones", HwState, 8),
        {"Setup / Reverb Output", "Reverb To Main Output", HwState, 28, Codec::BitFlag, false, 0x1, 0, 0, 0, 0, "", {}, 0},
        {"Setup / Reverb Output", "Reverb To Phones Output", HwState, 28, Codec::BitFlag, false, 0x2, 0, 0, 0, 0, "", {}, 0},
        Flag("Setup / Utility", "Master Level Backlight", HwState, 32),
        {"Setup / Stand Alone Clock", "Stand Alone Sample Rate", Config, 4, Codec::EnumValue, false, 0, 0, 0, 0, 0, "", kRates, 2},
        {"Hardware Panel", "Main Knob", Panel, 4, Codec::Scalar, true, 0, -1000, 0, -100.0, 0.0, "dB", {}, 0},
        {"Hardware Panel", "Phone Knob", Panel, 8, Codec::Scalar, true, 0, -1000, 0, -100.0, 0.0, "dB", {}, 0},
        {"Hardware Panel", "Mix Knob", Panel, 12, Codec::Scalar, true, 0, 0, 1000, 0.0, 100.0, "%", {}, 0},
        {"Hardware Panel", "Reverb Active", Panel, 20, Codec::Bool, true, 0, 0, 0, 0, 0, "", {}, 0},
        {"Hardware Panel", "Reverb Knob", Panel, 24, Codec::Scalar, true, 0, -1000, 0, -100.0, 0.0, "dB", {}, 0},
        {"Hardware Panel", "FireWire LED", Panel, 36, Codec::EnumIndex, true, 0, 0, 0, 0, 0, "", kLed, 0},
    };
    return fields;
}

struct MeterDef { const char* name; const char* shortName; uint32_t offset; };
const MeterDef kMeters[] = {
    {"Analog In 1", "IN1", 0}, {"Analog In 2", "IN2", 4}, {"Mic 1 Pre Boost", "MPB", 8}, {"Mixer Out 1", "MX1", 40},
    {"Mixer Out 2", "MX2", 44}, {"Stream In 1", "FW1", 48}, {"Stream In 2", "FW2", 52},
};

uint32_t BE(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
void PutBE(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v);
}

double Scale(int32_t raw, int32_t rMin, int32_t rMax, double vMin, double vMax) {
    raw = std::clamp(raw, rMin, rMax);
    if (rMax == rMin) return vMin;
    return vMin + double(raw - rMin) / double(rMax - rMin) * (vMax - vMin);
}

// ---------------------------------------------------------------------------
// IOFireWireLib access
// ---------------------------------------------------------------------------

struct Device {
    io_service_t service{0};
    IOCFPlugInInterface** plugin{nullptr};
    IOFireWireLibDeviceRef dev{nullptr};
    bool opened{false};

    ~Device() {
        if (dev) {
            if (opened) (*dev)->Close(dev);
            (*dev)->Release(dev);
        }
        if (plugin) IODestroyPlugInInterface(plugin);
        if (service) IOObjectRelease(service);
    }

    FWAddress Address(uint32_t diceOffset) const {
        const uint64_t a = kDiceBase + diceOffset;
        FWAddress addr;
        addr.nodeID = 0;
        addr.addressHi = uint16_t(a >> 32);
        addr.addressLo = uint32_t(a & 0xffffffffu);
        return addr;
    }

    IOReturn Read(uint32_t diceOffset, uint8_t* buf, uint32_t size) const {
        FWAddress addr = Address(diceOffset);
        UInt32 got = size;
        const IOReturn r = (*dev)->Read(dev, (*dev)->GetDevice(dev), &addr, buf, &got, false, 0);
        if (r == kIOReturnSuccess && got != size) return kIOReturnUnderrun;
        return r;
    }

    IOReturn WriteQuadlet(uint32_t diceOffset, uint32_t value) const {
        FWAddress addr = Address(diceOffset);
        uint8_t bytes[4];
        PutBE(bytes, value);
        UInt32 size = 4;
        return (*dev)->Write(dev, (*dev)->GetDevice(dev), &addr, bytes, &size, false, 0);
    }
};

uint32_t NumberProperty(io_service_t s, const char* key) {
    uint32_t value = 0;
    CFStringRef k = CFStringCreateWithCString(nullptr, key, kCFStringEncodingUTF8);
    CFTypeRef p = IORegistryEntryCreateCFProperty(s, k, kCFAllocatorDefault, 0);
    CFRelease(k);
    if (p) {
        if (CFGetTypeID(p) == CFNumberGetTypeID()) CFNumberGetValue(CFNumberRef(p), kCFNumberSInt32Type, &value);
        CFRelease(p);
    }
    return value;
}

std::string StringProperty(io_service_t s, const char* key) {
    std::string out;
    CFStringRef k = CFStringCreateWithCString(nullptr, key, kCFStringEncodingUTF8);
    CFTypeRef p = IORegistryEntryCreateCFProperty(s, k, kCFAllocatorDefault, 0);
    CFRelease(k);
    if (p) {
        if (CFGetTypeID(p) == CFStringGetTypeID()) {
            char buf[256] = {};
            CFStringGetCString(CFStringRef(p), buf, sizeof buf, kCFStringEncodingUTF8);
            out = buf;
        }
        CFRelease(p);
    }
    return out;
}

// Model_ID often lives on the unit, not the device: look at the children too.
uint32_t ModelId(io_service_t device) {
    uint32_t model = NumberProperty(device, "Model_ID");
    if (model) return model;
    io_iterator_t it = 0;
    if (IORegistryEntryGetChildIterator(device, kIOServicePlane, &it) == KERN_SUCCESS) {
        while (io_object_t child = IOIteratorNext(it)) {
            if (!model) model = NumberProperty(child, "Model_ID");
            IOObjectRelease(child);
        }
        IOObjectRelease(it);
    }
    return model;
}

int ListDevices() {
    io_iterator_t it = 0;
    if (IOServiceGetMatchingServices(kIOMasterPortDefault, IOServiceMatching("IOFireWireDevice"), &it) != KERN_SUCCESS) {
        std::fprintf(stderr, "Cannot enumerate FireWire devices.\n");
        return 1;
    }
    int count = 0;
    while (io_service_t s = IOIteratorNext(it)) {
        ++count;
        std::printf("vendor 0x%06x  model 0x%06x  %s %s\n", NumberProperty(s, "Vendor_ID"), ModelId(s),
                    StringProperty(s, "FireWire Vendor Name").c_str(), StringProperty(s, "FireWire Product Name").c_str());
        IOObjectRelease(s);
    }
    IOObjectRelease(it);
    if (!count) std::printf("No FireWire devices found.\n");
    return 0;
}

bool OpenKonnekt(Device& d) {
    io_iterator_t it = 0;
    if (IOServiceGetMatchingServices(kIOMasterPortDefault, IOServiceMatching("IOFireWireDevice"), &it) != KERN_SUCCESS) return false;
    while (io_service_t s = IOIteratorNext(it)) {
        if (!d.service && NumberProperty(s, "Vendor_ID") == kTcVendorId) {
            d.service = s;
        } else {
            IOObjectRelease(s);
        }
    }
    IOObjectRelease(it);
    if (!d.service) {
        std::fprintf(stderr, "No TC Electronic FireWire device found. Is the Konnekt connected and powered?\n");
        return false;
    }
    const uint32_t model = ModelId(d.service);
    if (model && model != kDesktop6ModelId) {
        std::fprintf(stderr, "Found TC Electronic model 0x%06x, not a Desktop Konnekt 6 (0x%06x).\n"
                             "The register table in this tool is for the Desktop Konnekt 6 only.\n", model, kDesktop6ModelId);
        return false;
    }

    SInt32 score = 0;
    if (IOCreatePlugInInterfaceForService(d.service, kIOFireWireLibTypeID, kIOCFPlugInInterfaceID, &d.plugin, &score) != kIOReturnSuccess || !d.plugin) {
        std::fprintf(stderr, "Cannot create the FireWire plug-in for the device.\n");
        return false;
    }
    if ((*d.plugin)->QueryInterface(d.plugin, CFUUIDGetUUIDBytes(kIOFireWireDeviceInterfaceID), (LPVOID*)&d.dev) != S_OK || !d.dev) {
        std::fprintf(stderr, "Cannot get the FireWire device interface.\n");
        return false;
    }
    const IOReturn r = (*d.dev)->Open(d.dev);
    if (r == kIOReturnSuccess) {
        d.opened = true;
    } else {
        std::fprintf(stderr, "Note: could not open the device exclusively (0x%08x).\n"
                             "The TC driver probably owns it. Trying to read anyway...\n", r);
    }
    return true;
}

bool ReadSegment(const Device& d, int seg, std::vector<uint8_t>& image) {
    const Segment& s = kSegments[seg];
    image.assign(s.size, 0);
    for (uint32_t pos = 0; pos < s.size; pos += kMaxFrame) {
        const uint32_t n = std::min(kMaxFrame, s.size - pos);
        const IOReturn r = d.Read(kKonnektBase + s.offset + pos, image.data() + pos, n);
        if (r != kIOReturnSuccess) {
            std::fprintf(stderr, "Read of %s failed (0x%08x).\n", s.name, r);
            if (!d.opened) {
                std::fprintf(stderr, "Unload the TC driver for the test and try again:\n"
                                     "  kextstat | grep -i tc        # find the TC Near driver's bundle id\n"
                                     "  sudo kextunload -b <bundle id>\n"
                                     "Reconnect the Konnekt or restart afterwards to get the TC driver back.\n");
            }
            return false;
        }
    }
    return true;
}

std::string Describe(const Field& f, const std::vector<std::vector<uint8_t>>& images, uint32_t* rawOut = nullptr) {
    const uint32_t q = BE(images[f.segment].data() + f.offset);
    if (rawOut) *rawOut = q;
    char buf[128];
    switch (f.codec) {
        case Codec::Bool: return q ? "on" : "off";
        case Codec::BitFlag: return (q & f.mask) ? "on" : "off";
        case Codec::Scalar:
            std::snprintf(buf, sizeof buf, "%.1f %s", Scale(int32_t(q), f.rawMin, f.rawMax, f.vMin, f.vMax), f.unit);
            return buf;
        case Codec::EnumIndex:
            return q < f.choices.size() ? f.choices[q].name : "unknown";
        case Codec::EnumValue:
            for (const auto& c : f.choices) if (c.raw == q) return c.name;
            return "unknown";
    }
    return "?";
}

bool ReadAll(const Device& d, std::vector<std::vector<uint8_t>>& images) {
    images.resize(5);
    for (int seg = 0; seg < 5; ++seg) {
        if (!ReadSegment(d, seg, images[seg])) return false;
    }
    return true;
}

int Dump(const Device& d) {
    std::vector<std::vector<uint8_t>> images;
    if (!ReadAll(d, images)) return 1;
    std::string group;
    for (const auto& f : Fields()) {
        if (group != f.group) {
            group = f.group;
            std::printf("\n[%s]\n", group.c_str());
        }
        uint32_t raw = 0;
        const std::string text = Describe(f, images, &raw);
        std::printf("  %-32s %-22s raw 0x%08x @ 0x%04x%s\n", f.name, text.c_str(), raw,
                    kSegments[f.segment].offset + f.offset, f.readOnly ? "  (read-only)" : "");
    }
    std::printf("\n[Meters]\n");
    for (const auto& m : kMeters) {
        const int32_t raw = int32_t(BE(images[Meter].data() + m.offset));
        std::printf("  %-32s %6.1f dB\n", m.name, Scale(raw, -1000, 0, -100.0, 0.0));
    }
    return 0;
}

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

int Set(const Device& d, const std::string& name, const std::string& valueText) {
    const Field* field = nullptr;
    for (const auto& f : Fields()) if (Lower(f.name) == Lower(name)) field = &f;
    if (!field) {
        std::fprintf(stderr, "Unknown control '%s'. Run 'konnekt-probe dump' to see the names.\n", name.c_str());
        return 1;
    }
    if (field->readOnly) {
        std::fprintf(stderr, "'%s' is read-only.\n", field->name);
        return 1;
    }
    std::vector<uint8_t> image;
    if (!ReadSegment(d, field->segment, image)) return 1;
    const uint32_t current = BE(image.data() + field->offset);
    uint32_t next = current;
    const std::string v = Lower(valueText);
    const bool on = v == "on" || v == "1" || v == "true" || v == "yes";
    const bool off = v == "off" || v == "0" || v == "false" || v == "no";

    switch (field->codec) {
        case Codec::Bool:
        case Codec::BitFlag: {
            if (!on && !off) { std::fprintf(stderr, "Use on or off.\n"); return 1; }
            if (field->codec == Codec::Bool) next = on ? 1 : 0;
            else next = on ? (current | field->mask) : (current & ~field->mask);
            break;
        }
        case Codec::Scalar: {
            char* end = nullptr;
            const double x = std::strtod(valueText.c_str(), &end);
            if (end == valueText.c_str()) { std::fprintf(stderr, "Give a number (%s).\n", field->unit); return 1; }
            const double t = (x - field->vMin) / (field->vMax - field->vMin);
            const double raw = field->rawMin + t * (field->rawMax - field->rawMin);
            next = uint32_t(std::clamp(int32_t(std::lround(raw)), field->rawMin, field->rawMax));
            break;
        }
        case Codec::EnumIndex:
        case Codec::EnumValue: {
            size_t hit = field->choices.size();
            for (size_t i = 0; i < field->choices.size(); ++i) {
                if (Lower(field->choices[i].name).find(v) != std::string::npos) { hit = i; break; }
            }
            if (hit == field->choices.size()) {
                std::fprintf(stderr, "Choose one of:");
                for (const auto& c : field->choices) std::fprintf(stderr, " \"%s\"", c.name);
                std::fprintf(stderr, "\n");
                return 1;
            }
            next = field->codec == Codec::EnumIndex ? uint32_t(hit) : field->choices[hit].raw;
            break;
        }
    }

    if (next == current) {
        std::printf("%s is already %s.\n", field->name, valueText.c_str());
        return 0;
    }
    const uint32_t offset = kKonnektBase + kSegments[field->segment].offset + field->offset;
    const IOReturn r = d.WriteQuadlet(offset, next);
    if (r != kIOReturnSuccess) {
        std::fprintf(stderr, "Write failed (0x%08x).\n", r);
        return 1;
    }
    // Read back what the device kept.
    std::vector<std::vector<uint8_t>> images(5);
    images[field->segment].clear();
    if (!ReadSegment(d, field->segment, images[field->segment])) return 1;
    uint32_t raw = 0;
    const std::string now = Describe(*field, images, &raw);
    std::printf("%s: wrote 0x%08x, device now reports %s (raw 0x%08x).\n", field->name, next, now.c_str(), raw);
    return raw == next ? 0 : 2;
}

volatile std::sig_atomic_t gStop = 0;

int Meters(const Device& d) {
    std::signal(SIGINT, [](int) { gStop = 1; });
    std::printf("Meters, Ctrl+C to stop.\n");
    std::vector<uint8_t> image;
    while (!gStop) {
        if (!ReadSegment(d, Meter, image)) return 1;
        std::string line;
        for (const auto& m : kMeters) {
            const double db = Scale(int32_t(BE(image.data() + m.offset)), -1000, 0, -100.0, 0.0);
            const int bars = std::clamp(int((db + 48.0) / 4.0), 0, 12);
            char cell[64];
            std::snprintf(cell, sizeof cell, "%s %-12s%6.1f  ", m.shortName,
                          std::string(size_t(bars), '#').c_str(), db);
            line += cell;
        }
        std::printf("\r%s", line.c_str());
        std::fflush(stdout);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    std::printf("\n");
    return 0;
}

// The whole first 16 KiB of the vendor area, relative to the Konnekt base:
// the known segments plus whatever else the firmware keeps there (the M40
// reverb settings are not in the Linux description).
const std::pair<uint32_t, uint32_t> kCaptureRegions[] = {{0x0000, 0x4000}};

int Snapshot(const Device& d, const std::string& path) {
    std::ofstream out(path);
    if (!out) { std::fprintf(stderr, "Cannot write %s.\n", path.c_str()); return 1; }
    out << "# konnekt-probe snapshot, offsets relative to DICE 0x" << std::hex << kKonnektBase << "\n";
    int failed = 0;
    for (const auto& region : kCaptureRegions) {
        for (uint32_t pos = region.first; pos < region.second; pos += 64) {
            uint8_t buf[64];
            if (d.Read(kKonnektBase + pos, buf, sizeof buf) != kIOReturnSuccess) {
                // A block read fails when it crosses into an unmapped area;
                // retry quadlet by quadlet so the mapped part is still saved.
                for (uint32_t q = 0; q < 64; q += 4) {
                    uint8_t quad[4];
                    char line[40];
                    if (d.Read(kKonnektBase + pos + q, quad, sizeof quad) != kIOReturnSuccess) {
                        ++failed;
                        continue;
                    }
                    std::snprintf(line, sizeof line, "%04x: %08x\n", pos + q, BE(quad));
                    out << line;
                }
                continue;
            }
            for (uint32_t q = 0; q < 64; q += 4) {
                char line[40];
                std::snprintf(line, sizeof line, "%04x: %08x\n", pos + q, BE(buf + q));
                out << line;
            }
        }
    }
    std::printf("Saved %s: 0x0000-0x%04x, %d quadlets unreadable (v3).\n", path.c_str(),
                kCaptureRegions[0].second, failed);
    return 0;
}

std::map<uint32_t, uint32_t> LoadSnapshot(const std::string& path) {
    std::map<uint32_t, uint32_t> values;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        unsigned off = 0, val = 0;
        if (line.empty() || line[0] == '#') continue;
        if (std::sscanf(line.c_str(), "%x: %x", &off, &val) == 2) values[off] = val;
    }
    return values;
}

const char* FieldAt(uint32_t offset) {
    for (const auto& f : Fields()) {
        if (kSegments[f.segment].offset + f.offset == offset) return f.name;
    }
    return "";
}

int Diff(const std::string& a, const std::string& b) {
    const auto before = LoadSnapshot(a);
    const auto after = LoadSnapshot(b);
    if (before.empty() || after.empty()) { std::fprintf(stderr, "Cannot read one of the snapshots.\n"); return 1; }
    int changes = 0;
    for (const auto& [off, val] : after) {
        const auto it = before.find(off);
        if (it == before.end() || it->second == val) continue;
        ++changes;
        std::printf("0x%04x: %08x -> %08x  (%d -> %d)  %s\n", off, it->second, val,
                    int32_t(it->second), int32_t(val), FieldAt(off));
    }
    if (!changes) std::printf("No differences.\n");
    return 0;
}

int RawRead(const Device& d, uint32_t offset, uint32_t count) {
    std::vector<uint8_t> buf(count * 4);
    const IOReturn r = d.Read(kKonnektBase + offset, buf.data(), uint32_t(buf.size()));
    if (r != kIOReturnSuccess) { std::fprintf(stderr, "Read failed (0x%08x).\n", r); return 1; }
    for (uint32_t i = 0; i < count; ++i) std::printf("0x%04x: %08x\n", offset + i * 4, BE(buf.data() + i * 4));
    return 0;
}


// ---------------------------------------------------------------------------
// Browser panel: a tiny HTTP server on 127.0.0.1 with the same field table.
// ---------------------------------------------------------------------------

double NumericValue(const Field& f, const std::vector<std::vector<uint8_t>>& images) {
    const uint32_t q = BE(images[f.segment].data() + f.offset);
    switch (f.codec) {
        case Codec::Bool: return q ? 1 : 0;
        case Codec::BitFlag: return (q & f.mask) ? 1 : 0;
        case Codec::Scalar: return Scale(int32_t(q), f.rawMin, f.rawMax, f.vMin, f.vMax);
        case Codec::EnumIndex: return q < f.choices.size() ? double(q) : -1;
        case Codec::EnumValue:
            for (size_t i = 0; i < f.choices.size(); ++i) if (f.choices[i].raw == q) return double(i);
            return -1;
    }
    return 0;
}

const char* KindName(Codec c) {
    switch (c) {
        case Codec::Bool: case Codec::BitFlag: return "bool";
        case Codec::Scalar: return "scalar";
        default: return "enum";
    }
}

// Polling like the Linux runtime: meters, the front panel and the hardware
// state (scene, meter source, dim: what the Konnekt's own buttons change) every 50 ms
// (/meters), the settings every 2 s (/state) or right after a change.
std::vector<std::vector<uint8_t>> gCache;

std::string StateJson(const Device& d, bool& ok) {
    ok = ReadAll(d, gCache);
    const auto& images = gCache;
    std::ostringstream o;
    if (!ok) { o << "{\"ok\":false}"; return o.str(); }
    o << "{\"ok\":true,\"fields\":[";
    const auto& fields = Fields();
    for (size_t i = 0; i < fields.size(); ++i) {
        const Field& f = fields[i];
        char num[32];
        std::snprintf(num, sizeof num, "%.2f", NumericValue(f, images));
        o << (i ? "," : "") << "{\"id\":" << i << ",\"group\":\"" << f.group << "\",\"name\":\"" << f.name
          << "\",\"kind\":\"" << KindName(f.codec) << "\",\"ro\":" << (f.readOnly ? "true" : "false")
          << ",\"value\":" << num << ",\"min\":" << f.vMin << ",\"max\":" << f.vMax << ",\"unit\":\"" << f.unit
          << "\",\"choices\":[";
        for (size_t c = 0; c < f.choices.size(); ++c) o << (c ? "," : "") << "\"" << f.choices[c].name << "\"";
        o << "]}";
    }
    o << "],\"meters\":[";
    const auto& meter = images[Meter];
    for (size_t m = 0; m < sizeof kMeters / sizeof kMeters[0]; ++m) {
        char num[32];
        std::snprintf(num, sizeof num, "%.1f",
                      Scale(int32_t(BE(meter.data() + kMeters[m].offset)), -1000, 0, -100.0, 0.0));
        o << (m ? "," : "") << "{\"name\":\"" << kMeters[m].name << "\",\"db\":" << num << "}";
    }
    o << "]}";
    return o.str();
}

std::string MetersJson(const Device& d) {
    if (gCache.size() != 5) { bool ok; StateJson(d, ok); if (!ok) return "{\"ok\":false}"; }
    if (!ReadSegment(d, Meter, gCache[Meter]) || !ReadSegment(d, Panel, gCache[Panel]) ||
        !ReadSegment(d, HwState, gCache[HwState])) return "{\"ok\":false}";
    std::ostringstream o;
    o << "{\"ok\":true,\"panel\":[";
    const auto& fields = Fields();
    bool first = true;
    for (size_t i = 0; i < fields.size(); ++i) {
        if (fields[i].segment != Panel && fields[i].segment != HwState) continue;
        char num[32];
        std::snprintf(num, sizeof num, "%.2f", NumericValue(fields[i], gCache));
        o << (first ? "" : ",") << "[" << i << "," << num << "]";
        first = false;
    }
    o << "],\"meters\":[";
    for (size_t m = 0; m < sizeof kMeters / sizeof kMeters[0]; ++m) {
        char num[32];
        std::snprintf(num, sizeof num, "%.1f",
                      Scale(int32_t(BE(gCache[Meter].data() + kMeters[m].offset)), -1000, 0, -100.0, 0.0));
        o << (m ? "," : "") << "{\"name\":\"" << kMeters[m].name << "\",\"db\":" << num << "}";
    }
    o << "]}";
    return o.str();
}

// value: 0/1 for switches, a number in the field's unit, or a choice index.
bool WebSet(const Device& d, size_t id, double value) {
    const auto& fields = Fields();
    if (id >= fields.size() || fields[id].readOnly) return false;
    const Field& f = fields[id];
    std::vector<uint8_t> image;
    if (!ReadSegment(d, f.segment, image)) return false;
    const uint32_t current = BE(image.data() + f.offset);
    uint32_t next = current;
    switch (f.codec) {
        case Codec::Bool: next = value != 0 ? 1 : 0; break;
        case Codec::BitFlag: next = value != 0 ? (current | f.mask) : (current & ~f.mask); break;
        case Codec::Scalar: {
            const double t = (value - f.vMin) / (f.vMax - f.vMin);
            next = uint32_t(std::clamp(int32_t(std::lround(f.rawMin + t * (f.rawMax - f.rawMin))), f.rawMin, f.rawMax));
            break;
        }
        case Codec::EnumIndex:
        case Codec::EnumValue: {
            const long i = std::lround(value);
            if (i < 0 || size_t(i) >= f.choices.size()) return false;
            next = f.codec == Codec::EnumIndex ? uint32_t(i) : f.choices[size_t(i)].raw;
            break;
        }
    }
    if (next == current) return true;
    return d.WriteQuadlet(kKonnektBase + kSegments[f.segment].offset + f.offset, next) == kIOReturnSuccess;
}

const char* kPanelHtml = R"HTML(<!DOCTYPE html>
<html><head><meta charset="utf-8"><title>elRadisto KONNEKT 6 CONTROL</title>
<style>
:root{--win:#3b3f44;--face:#c7c9cb;--col:#d9dbdc;--col2:#bfc1c3;--disp:#0d0f10;--lcd:#46c6f2;--lcd2:#2a7fa0;--ink:#2b2d30;--ink2:#5d6166;--edge:#8c9094}
*{box-sizing:border-box;user-select:none;-webkit-user-select:none}
body{margin:0;background:#6f7378;font:10px -apple-system,"Helvetica Neue",Helvetica,Arial,sans-serif;color:var(--ink)}
.win{width:760px;margin:20px auto;background:var(--win);border-radius:7px;padding:0 6px 6px;box-shadow:0 14px 40px #0009;border:1px solid #1d1f21}
.title{height:22px;display:flex;align-items:center;justify-content:center;color:#e8e8e8;font-size:10px;letter-spacing:.12em;font-weight:600}
.bar{display:flex;align-items:flex-end;gap:4px;padding:4px 6px 0;background:linear-gradient(#5c6066,#474b50);border-radius:4px 4px 0 0}
.devtab{background:linear-gradient(#e3e4e5,#c3c5c7);border:1px solid #6c7075;border-bottom:none;border-radius:4px 4px 0 0;padding:4px 14px 3px;text-align:center;font-size:8px;letter-spacing:.08em;color:var(--ink)}
.devtab .lcdmini{width:96px;height:18px;margin:0 auto 3px;background:var(--disp);border:1px solid #000;border-radius:2px;display:flex;align-items:center;justify-content:center;color:var(--lcd);font-size:8px;letter-spacing:.1em}
#status{margin-left:auto;color:#c9cdd1;font-size:9px;padding-bottom:6px}#status.ok{color:#8fe39b}
.face{background:var(--face);padding:8px;border:1px solid #6c7075;border-top:none}
.sub{display:flex;gap:6px;margin-bottom:8px}
.sub button{font-size:9px;letter-spacing:.08em;padding:3px 14px;border:1px solid #6e7277;border-radius:2px;background:linear-gradient(#eceded,#c9cbcd);color:var(--ink);cursor:pointer}
.sub button.on{background:linear-gradient(#ffe98a,#f1c84a);border-color:#8a7326}
.frame{display:flex;border:1px solid #777b80;background:#aeb1b4;gap:2px;padding:2px;height:454px}
.col{background:linear-gradient(90deg,var(--col),#e4e6e7 50%,var(--col));display:flex;flex-direction:column;border:1px solid #8d9196}
.col>h3{margin:0;height:20px;line-height:20px;text-align:center;font-size:8px;letter-spacing:.1em;font-weight:700;color:var(--ink);border-bottom:1px solid #9a9ea2}
.col>h3.r{text-align:right;padding-right:8px}
.disp{background:var(--disp);height:98px;border-bottom:2px solid #000;position:relative;display:flex;justify-content:center;gap:5px;padding:8px 6px 6px;color:var(--lcd)}
.tag{position:absolute;right:6px;top:8px;text-align:right;font-size:8.5px;line-height:13px;letter-spacing:.04em}
.scale{display:flex;flex-direction:column;justify-content:space-between;height:82px;font-size:7px;color:#7d8790;text-align:right;padding-right:2px}
.mbar{width:7px;height:82px;background:#050606;border:1px solid #23272a;position:relative}
.mfill{position:absolute;left:0;right:0;bottom:0;background:linear-gradient(to top,var(--lcd2) 0%,var(--lcd) 70%,#d9f4ff 92%,#ff6b57 98%);background-size:100% 82px;background-position:bottom}
.mrow{display:flex;gap:2px;align-items:flex-end}
.strip{width:100px}.strip .body{flex:1;display:flex;flex-direction:column;align-items:center;padding-top:8px}
.kn{display:flex;align-items:center;gap:6px;margin:3px 0 3px 10px;align-self:flex-start;cursor:ns-resize}
.kn svg{display:block}.kn .kl{font-size:8px;letter-spacing:.08em;color:var(--ink)}.kn .kv{font-size:8px;color:var(--ink2);font-variant-numeric:tabular-nums;min-width:30px}
.kn.ro,.kn.off{cursor:default}.kn.off{opacity:.55}
.sep{width:86%;border-top:1px dotted #8d9196;margin:4px 0}
.fader{position:relative;width:46px;height:162px;cursor:ns-resize;background:linear-gradient(#c3c5c7,#d2d4d5);border:1px solid #9a9ea2;border-radius:3px;margin-top:4px}
.ftrack{position:absolute;left:20px;top:10px;bottom:10px;width:6px;background:#1a1c1e;border-radius:3px;box-shadow:inset 0 1px 2px #000}
.fticks{position:absolute;left:5px;right:5px;top:10px;bottom:10px;background:repeating-linear-gradient(to bottom,#6d7176 0 1px,transparent 1px 11px);-webkit-mask:linear-gradient(to right,#000 0 9px,transparent 9px 27px,#000 27px);mask:linear-gradient(to right,#000 0 9px,transparent 9px 27px,#000 27px)}
.fcap{position:absolute;left:6px;width:34px;height:30px;margin-top:-15px;border-radius:2px;background:linear-gradient(#f4f5f5,#b9bcbf 30%,#8e9296 50%,#b9bcbf 70%,#e1e3e4);border:1px solid #44484c;box-shadow:0 3px 5px #0007}
.fcap::after{content:"";position:absolute;left:2px;right:2px;top:14px;height:1px;background:#1b1d1f}
.fval{font-size:8px;color:var(--ink2);margin-top:3px;font-variant-numeric:tabular-nums}
.chname{margin:auto 6px 6px;height:20px;line-height:20px;text-align:center;background:linear-gradient(#cfd1d3,#b7babd);border:1px solid #7f8388;border-radius:2px;font-size:8px;letter-spacing:.08em}
.lbtn{display:flex;align-items:center;gap:5px;background:linear-gradient(#e6e7e8,#c4c6c8);border:1px solid #7c8085;border-radius:2px;padding:3px 6px;font-size:8px;letter-spacing:.06em;color:var(--ink);cursor:pointer}
.lbtn i{width:12px;height:8px;border-radius:1px;background:#3c4a4f;border:1px solid #1d2326;flex:none}
.strip .lbtn{padding:3px 4px;gap:3px}.strip .lbtn i{width:9px}.lbtn.on i{background:var(--lcd);box-shadow:0 0 5px var(--lcd)}.lbtn[disabled]{cursor:default}
.cp{width:96px}.cp .disp{justify-content:flex-start;align-items:flex-start;font-size:8px}
.led{display:inline-block;width:9px;height:6px;background:var(--lcd);box-shadow:0 0 5px var(--lcd);margin-right:4px}
.scenes{display:flex;flex-direction:column;gap:5px;padding:74px 8px 0}
.scenes .h{font-size:8px;font-weight:700;letter-spacing:.08em;margin-bottom:2px}
.scene{display:flex;flex-direction:column;align-items:center;gap:2px;cursor:pointer}
.scene .pad{width:74px;height:22px;display:flex;align-items:center;gap:6px;padding:0 5px;background:linear-gradient(#e6e7e8,#c4c6c8);border:1px solid #7c8085;border-radius:3px}
.scene .pad i{width:12px;height:12px;background:#3c4a4f;border:1px solid #1d2326;border-radius:1px}
.scene.on .pad i{background:var(--lcd);box-shadow:0 0 5px var(--lcd)}
.scene svg{flex:1}.scene span{font-size:7.5px;letter-spacing:.06em}
.rev{flex:1}.rev .disp{gap:10px;justify-content:space-between;padding:8px 10px}
.revscreen{flex:1;align-self:center;height:62px;background:#15181a;border:1px solid #2b3034;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:3px;color:#3e4a50;font-size:17px;letter-spacing:.12em;font-weight:700}
.revscreen small{font-size:8px;letter-spacing:.08em;font-weight:400;color:#56646b}
.revscreen.on{color:var(--lcd);text-shadow:0 0 8px #46c6f277}.revscreen.on small{color:var(--lcd2)}
.types{display:flex;gap:10px;justify-content:center;padding:12px 0 8px}
.type{width:62px;height:30px;border-radius:3px;display:flex;align-items:center;gap:5px;padding:0 6px;color:#fff;font-size:8px;letter-spacing:.06em;opacity:.55}
.type i{width:12px;height:10px;background:#263034;border:1px solid #0c0f10}
.params{display:flex;justify-content:space-around;background:#c3c5c7;border-top:1px solid #a4a8ac;border-bottom:1px solid #a4a8ac;padding:6px 0}
.mixrow{display:flex;justify-content:flex-end;padding:6px 18px}
.revnote{margin:auto 10px 8px;font-size:8.5px;line-height:1.45;color:var(--ink2)}
.brand{font-size:7.5px;letter-spacing:.08em;color:var(--ink2);padding:0 10px 8px;font-weight:700}
.out{width:92px}.out .disp{height:auto;flex-direction:column;align-items:center;gap:4px;padding:8px 4px}
.out .grp{display:flex;gap:4px;align-items:flex-end}.out .cap{font-size:7px;color:#7d8790;text-align:center;letter-spacing:.06em}
.rd{display:flex;justify-content:space-between;padding:5px 8px;font-size:8px;border-bottom:1px dotted #a4a8ac}.rd b{font-weight:600}
.setup{display:grid;grid-template-columns:repeat(3,1fr);gap:6px;padding:6px;flex:1;align-content:start;background:var(--col)}
.box{background:linear-gradient(#e5e6e7,#d3d5d6);border:1px solid #8d9196;border-radius:2px}
.box h4{margin:0;padding:4px 8px;font-size:8px;letter-spacing:.1em;background:linear-gradient(#5b6066,#44484d);color:#eef0f1}
.box .in{padding:8px;display:flex;flex-direction:column;gap:6px}
.box .lab{font-size:8px;font-weight:700;letter-spacing:.06em;color:var(--ink2)}
.foot{height:18px;display:flex;align-items:center;justify-content:flex-end;padding:0 8px;color:#c9cdd1;font-size:8px;letter-spacing:.1em}
</style></head><body>
<div class="win">
 <div class="title">elRadisto KONNEKT 6 CONTROL</div>
 <div class="bar"><div class="devtab"><div class="lcdmini">KONNEKT 6</div>DESKTOPKONNEKT6</div><span id="status">connecting…</span></div>
 <div class="face">
  <div class="sub" id="tabs"></div>
  <div class="frame" id="page"></div>
 </div>
 <div class="foot">konnekt-probe</div>
</div>
<script>
var state=null,page="Mixer",builtKey="",updaters=[],dragging=null,lastSend=0,sendTimer=null;
function el(t,c,p,txt){var e=document.createElement(t);if(c)e.className=c;if(p)p.appendChild(e);if(txt!=null)e.textContent=txt;return e}
function F(n){for(var i=0;i<state.fields.length;i++)if(state.fields[i].name===n)return state.fields[i];return null}
function M(n){for(var i=0;i<state.meters.length;i++)if(state.meters[i].name===n)return state.meters[i].db;return -100}
function dbText(v){return v<=-99.9?"-\u221e":(v>0?"+":"")+v.toFixed(1)}
function panText(v){v=Math.round(v);return v===0?"C":(v<0?"L"+(-v):"R"+v)}
function post(f,v){fetch("/set?id="+f.id+"&v="+v).then(function(r){return r.json()}).then(function(s){if(s.ok&&!dragging){state=s;refresh()}})}
function sendSoon(f,v,final){clearTimeout(sendTimer);var now=Date.now();if(final||now-lastSend>70){lastSend=now;post(f,v)}else sendTimer=setTimeout(function(){lastSend=Date.now();post(f,v)},70)}
var NS="http://www.w3.org/2000/svg";
function svg(w,h,inner){var s=document.createElementNS(NS,"svg");s.setAttribute("width",w);s.setAttribute("height",h);s.innerHTML=inner;return s}
// Black ridged knob with a white pointer, 270 degree sweep.
function knobSvg(size){var c=size/2,r=c-3,ticks="";for(var i=0;i<=10;i++){var a=(-135+27*i-90)*Math.PI/180;ticks+='<line x1="'+(c+(r+1)*Math.cos(a))+'" y1="'+(c+(r+1)*Math.sin(a))+'" x2="'+(c+(r+3)*Math.cos(a))+'" y2="'+(c+(r+3)*Math.sin(a))+'" stroke="#555a5f" stroke-width="1"/>'}
 return svg(size,size,ticks+'<circle cx="'+c+'" cy="'+c+'" r="'+(r-1)+'" fill="#16181a" stroke="#000"/><circle cx="'+c+'" cy="'+c+'" r="'+(r-4)+'" fill="url(#kg)"/><defs><radialGradient id="kg" cx="40%" cy="35%"><stop offset="0" stop-color="#6b7075"/><stop offset="1" stop-color="#1d1f22"/></radialGradient></defs><line class="ind" x1="'+c+'" y1="'+c+'" x2="'+c+'" y2="'+(c-r+4)+'" stroke="#fff" stroke-width="2" stroke-linecap="round"/>')}
function knob(parent,f,label,fmt,resetTo,size,off){size=size||34;var w=el("div","kn"+(f&&f.ro?" ro":"")+(off?" off":""),parent);var s=knobSvg(size);w.appendChild(s);var t=el("div","",w);el("div","kl",t,label);var val=el("div","kv",t);var cur=f?f.value:0;
 function show(v){cur=v;if(!f){s.querySelector(".ind").setAttribute("transform","rotate(0 "+size/2+" "+size/2+")");return}var a=-135+270*(v-f.min)/(f.max-f.min);s.querySelector(".ind").setAttribute("transform","rotate("+a+" "+size/2+" "+size/2+")");val.textContent=fmt(v)}
 if(f&&!f.ro&&!off){w.addEventListener("pointerdown",function(e){e.preventDefault();w.setPointerCapture(e.pointerId);var y0=e.clientY,v0=cur;dragging=f.id;
  function mv(ev){var v=Math.max(f.min,Math.min(f.max,v0+(y0-ev.clientY)/160*(f.max-f.min)));show(v);sendSoon(f,v,false)}
  function up(){w.removeEventListener("pointermove",mv);w.removeEventListener("pointerup",up);dragging=null;sendSoon(f,cur,true)}
  w.addEventListener("pointermove",mv);w.addEventListener("pointerup",up)});
  if(resetTo!=null)w.addEventListener("dblclick",function(){show(resetTo);post(f,resetTo)})}
 updaters.push(function(){if(!f)return;f=F(f.name);if(dragging!==f.id)show(f.value)});show(cur);return w}
function pos2db(p){return p<0.05?-100:-60*(1-(p-0.05)/0.95)}function db2pos(d){return d<=-60?(d<=-99.9?0:0.05):0.05+0.95*(1+d/60)}
function fader(parent,f){var w=el("div","fader",parent);el("div","fticks",w);el("div","ftrack",w);var cap=el("div","fcap",w);var v=el("div","fval",parent);var p=db2pos(f.value),H=142;
 function show(np){p=np;cap.style.top=(10+(1-p)*H)+"px";v.textContent=dbText(pos2db(p))+" dB"}
 w.addEventListener("pointerdown",function(e){e.preventDefault();w.setPointerCapture(e.pointerId);var y0=e.clientY,p0=p;dragging=f.id;
  function mv(ev){var np=Math.max(0,Math.min(1,p0+(y0-ev.clientY)/H));show(np);sendSoon(f,pos2db(np),false)}
  function up(){w.removeEventListener("pointermove",mv);w.removeEventListener("pointerup",up);dragging=null;sendSoon(f,pos2db(p),true)}
  w.addEventListener("pointermove",mv);w.addEventListener("pointerup",up)});
 w.addEventListener("dblclick",function(){show(db2pos(0));post(f,0)});
 updaters.push(function(){f=F(f.name);if(dragging!==f.id)show(db2pos(f.value))});show(p)}
function bars(parent,names,scale){var row=el("div","mrow",parent);if(scale){var sc=el("div","scale",row);["0","-6","-12","-24","-48"].forEach(function(t){el("div","",sc,t)})}
 var fills=names.map(function(){return el("div","mfill",el("div","mbar",row))});
 updaters.push(function(){names.forEach(function(n,i){fills[i].style.height=(Math.max(0,Math.min(1,(M(n)+60)/60))*100)+"%"})});return row}
function lbtn(parent,f,text,ro){var b=el("button","lbtn",parent);el("i","",b);el("span","",b,text);if(ro||!f||f.ro)b.disabled=true;else b.onclick=function(){post(f,f.value?0:1)};
 updaters.push(function(){if(!f)return;f=F(f.name);b.classList.toggle("on",!!f.value)});return b}
function radio(parent,f,labels){var btns=f.choices.map(function(c,i){var b=el("button","lbtn",parent);el("i","",b);el("span","",b,labels?labels[i]:c);if(!f.ro)b.onclick=function(){post(f,i)};else b.disabled=true;return b});
 updaters.push(function(){f=F(f.name);btns.forEach(function(b,i){b.classList.toggle("on",i===f.value)})})}
function col(parent,title,cls,right){var c=el("div","col"+(cls?" "+cls:""),parent);el("h3",right?"r":"",c,title);return c}
var ICON={mic:'<rect x="3" y="3" width="6" height="10" rx="3" fill="#2b2d30"/><line x1="6" y1="13" x2="6" y2="17" stroke="#2b2d30" stroke-width="1.5"/>',
 gtr:'<path d="M4 15c-2-2-1-5 2-6l5-5 2 2-5 5c-1 3-4 4-4 4z" fill="#2b2d30"/>',
 jack:'<rect x="2" y="7" width="10" height="4" rx="1" fill="#2b2d30"/><rect x="12" y="8" width="6" height="2" fill="#2b2d30"/>'};
function scene(parent,f,i,label,icons){var s=el("div","scene",parent);var pad=el("div","pad",s);el("i","",pad);var g=svg(44,18,icons.map(function(k,j){return '<g transform="translate('+(j*22)+',0)">'+ICON[k]+'</g>'}).join(""));pad.appendChild(g);el("span","",s,label);
 s.onclick=function(){post(F("Scene"),i)};updaters.push(function(){s.classList.toggle("on",F("Scene").value===i)})}
function strip(parent,cfg,ch){var s=col(parent,"CHANNEL STRIP","strip");var d=el("div","disp",s);bars(d,cfg.meters,true);var tag=el("div","tag",d);tag.innerHTML="CH: 0"+ch+"<br>"+cfg.kind;
 var b=el("div","body",s);knob(b,F(cfg.pan),cfg.panLabel||"PAN",panText,0);knob(b,F(cfg.send),"SEND",dbText,0);
 if(cfg.extra){var ex=el("div","",b);ex.style.cssText="display:flex;gap:4px;margin:2px 0";cfg.extra.forEach(function(x){lbtn(ex,F(x[0]),x[1])})}
 el("div","sep",b);fader(b,F(cfg.level));el("div","chname",s,cfg.title)}
var SCENES=[[{title:"MIC 1",kind:"MIC",meters:["Mic 1 Pre Boost","Analog In 1"],level:"Mic 1 Level",pan:"Mic 1 Pan",send:"Mic 1 Send",extra:[["Mic 1 48V","48V"],["Mic 1 Boost","BOOST"]]},{title:"INST 2",kind:"INST",meters:["Analog In 2"],level:"Inst 2 Level",pan:"Inst 2 Pan",send:"Inst 2 Send"}],
 [{title:"INST 1",kind:"INST",meters:["Analog In 1"],level:"Inst 1 Level",pan:"Inst 1 Pan",send:"Inst 1 Send"},{title:"INST 2",kind:"INST",meters:["Analog In 2"],level:"Inst 2 Level (Inst + Inst)",pan:"Inst 2 Pan (Inst + Inst)",send:"Inst 2 Send (Inst + Inst)"}],
 [{title:"STEREO IN",kind:"STEREO",meters:["Analog In 1","Analog In 2"],level:"Stereo In Level",pan:"Stereo In Balance",panLabel:"BAL",send:"Stereo In Send"}]];
function buildMixer(pg,sc){var cp=col(pg,"CONTROL PANEL","cp");var d=el("div","disp",cp);d.innerHTML='<span><span class="led"></span>ON</span>';
 var ss=el("div","scenes",cp);ss.style.paddingTop="14px";el("div","h",ss,"SCENE");scene(ss,F("Scene"),0,"MIC + INST",["mic","gtr"]);scene(ss,F("Scene"),1,"INST + INST",["gtr","gtr"]);scene(ss,F("Scene"),2,"STEREO IN",["jack","jack"]);
 SCENES[sc].forEach(function(cfg,i){strip(pg,cfg,i+1)});
 var rv=col(pg,"REVERB PANEL","rev",true);var rd=el("div","disp",rv);bars(rd,["Mixer Out 1"],true).style.visibility="hidden";var scr=el("div","revscreen",rd);var st=el("div","",scr,"POWER OFF");var sub=el("small","",scr,"");
 updaters.push(function(){var on=!!F("Reverb Active").value;scr.classList.toggle("on",on);st.textContent=on?"ACTIVE":"POWER OFF";sub.textContent="RETURN "+dbText(F("Reverb Knob").value)+" dB"});
 var ty=el("div","types",rv);[["HALL","#3d6fb0"],["ROOM","#a8693c"],["PLATE","#7c3f8e"]].forEach(function(t){var x=el("div","type",ty);x.style.background="linear-gradient("+t[1]+","+t[1]+"cc)";el("i","",x);el("span","",x,t[0])});
 var pr=el("div","params",rv);knob(pr,null,"PRE DELAY",null,null,40,true);knob(pr,null,"DECAY TIME",null,null,40,true);knob(pr,null,"HI COLOR",null,null,40,true);
 var mr=el("div","mixrow",rv);knob(mr,null,"MIX",null,null,40,true);
 el("div","revnote",rv,"The reverb is computed on the computer by TC's software; its type and parameters are not stored in the Konnekt and cannot be set here. Power and return level follow the REVERB knob on the unit.");
 var o=col(pg,"OUTPUT","out");var od=el("div","disp",o);var g=el("div","grp",od);bars(g,["Mixer Out 1","Mixer Out 2"],true);bars(g,["Stream In 1","Stream In 2"],false);el("div","cap",od,"MIX      DAW");
 [["Main Knob","MAIN"],["Phone Knob","PHONES"],["Mix Knob","MIX"]].forEach(function(k){var r=el("div","rd",o);el("span","",r,k[1]);var b=el("b","",r);updaters.push(function(){var f=F(k[0]);b.textContent=f.unit==="%"?Math.round(f.value)+" %":dbText(f.value)})})}
function box(parent,title){var b=el("div","box",parent);el("h4","",b,title);return el("div","in",b)}
function buildSetup(pg){var g=el("div","setup",pg);
 var o=box(g,"OUTPUT");el("div","lab",o,"SPEAKER DIM");lbtn(o,F("Speaker Dim"),"DIM");knob(o,F("Speaker Dim Level"),"DIM LEVEL",function(v){return dbText(v)+" dB"});lbtn(o,F("Main Output Mono"),"MAIN OUTPUT MONO");
 var m=box(g,"METER");el("div","lab",m,"SOURCE");radio(m,F("Meter Source"),["INPUT","PRE","POST"]);
 var h=box(g,"HEADPHONES");el("div","lab",h,"SOURCE");radio(h,F("Headphone Source"),["MAIN MIX","DAW (FIREWIRE 3+4)"]);el("div","lab",h,"HEADPHONE CONTROL");lbtn(h,F("Big Knob Controls Headphones"),"USE BIG VOLUME KNOB");
 var r=box(g,"REVERB OUTPUT");lbtn(r,F("Reverb To Main Output"),"TO MAIN");lbtn(r,F("Reverb To Phones Output"),"TO PHONES");
 var u=box(g,"UTILITY");lbtn(u,F("Master Level Backlight"),"MASTER LEVEL BACKLIGHT");
 var c=box(g,"STAND ALONE CLOCK");el("div","lab",c,"SYNC SOURCE: INTERNAL");el("div","lab",c,"SAMPLE RATE");radio(c,F("Stand Alone Sample Rate"),["44.1 kHz","48 kHz","88.2 kHz","96 kHz"])}
function buildAbout(pg){var g=el("div","setup",pg);var a=box(g,"DEVICE");[["Model","Desktop Konnekt 6"],["Vendor ID","0x000166"],["Model ID","0x000024"]].forEach(function(x){var r=el("div","rd",a);el("span","",r,x[0]);el("b","",r,x[1])});
 var hw=box(g,"HARDWARE PANEL");["Main Knob","Phone Knob","Mix Knob","Reverb Knob"].forEach(function(n){var r=el("div","rd",hw);el("span","",r,n);var b=el("b","",r);updaters.push(function(){var f=F(n);b.textContent=f.unit==="%"?Math.round(f.value)+" %":dbText(f.value)+" dB"})});
 var r=el("div","rd",hw);el("span","",r,"FireWire LED");var b=el("b","",r);updaters.push(function(){var f=F("FireWire LED");b.textContent=f.choices[f.value]||"?"});
 var l=box(g,"INDICATORS");lbtn(l,F("Reverb LED"),"REVERB LED",true);lbtn(l,F("Reverb Active"),"REVERB ACTIVE",true)}
function build(){var pg=document.getElementById("page");pg.innerHTML="";updaters=[];var sc=F("Scene").value;
 if(page==="Mixer")buildMixer(pg,sc<0?0:sc);else if(page==="Setup")buildSetup(pg);else buildAbout(pg);builtKey=page+(page==="Mixer"?sc:"")}
function refresh(){if(!state)return;var key=page+(page==="Mixer"?F("Scene").value:"");if(key!==builtKey)build();updaters.forEach(function(u){u()})}
function tabs(){var t=document.getElementById("tabs");t.innerHTML="";["Mixer","Setup","About"].forEach(function(p){var b=el("button",p===page?"on":"",t,p.toUpperCase());b.onclick=function(){page=p;builtKey="";tabs();refresh()}})}
function poll(){fetch("/state").then(function(r){return r.json()}).then(function(s){var st=document.getElementById("status");st.textContent=s.ok?"connected":"read failed";st.className=s.ok?"ok":"";if(s.ok&&!dragging){state=s;refresh()}}).catch(function(){document.getElementById("status").textContent="konnekt-probe is not running"}).then(function(){setTimeout(poll,2000)})}
function pollMeters(){fetch("/meters").then(function(r){return r.json()}).then(function(m){if(m.ok&&state){state.meters=m.meters;m.panel.forEach(function(p){if(dragging!==p[0])state.fields[p[0]].value=p[1]});if(!dragging)refresh()}}).catch(function(){}).then(function(){setTimeout(pollMeters,50)})}
tabs();poll();pollMeters();
</script></body></html>
)HTML";

void Reply(int fd, const char* type, const std::string& body) {
    std::ostringstream h;
    h << "HTTP/1.1 200 OK\r\nContent-Type: " << type << "\r\nContent-Length: " << body.size()
      << "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
    const std::string head = h.str();
    send(fd, head.data(), head.size(), 0);
    send(fd, body.data(), body.size(), 0);
}

std::string QueryParam(const std::string& path, const std::string& key) {
    const auto q = path.find('?');
    if (q == std::string::npos) return {};
    std::istringstream in(path.substr(q + 1));
    std::string pair;
    while (std::getline(in, pair, '&')) {
        const auto eq = pair.find('=');
        if (eq != std::string::npos && pair.substr(0, eq) == key) return pair.substr(eq + 1);
    }
    return {};
}

int ServePanel(const Device& d, int port) {
    std::signal(SIGPIPE, SIG_IGN);
    const int srv = socket(AF_INET, SOCK_STREAM, 0);
    int yes = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(uint16_t(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // this Mac only
    if (bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || listen(srv, 8) != 0) {
        std::fprintf(stderr, "Cannot listen on port %d (already in use?).\n", port);
        return 1;
    }
    std::printf("Konnekt panel: open http://127.0.0.1:%d in the browser. Ctrl+C to stop.\n", port);
    char url[64];
    std::snprintf(url, sizeof url, "open http://127.0.0.1:%d", port);
    std::system(url);
    for (;;) {
        const int fd = accept(srv, nullptr, nullptr);
        if (fd < 0) continue;
        char buf[2048];
        const ssize_t n = recv(fd, buf, sizeof buf - 1, 0);
        if (n > 0) {
            buf[n] = 0;
            std::istringstream line(buf);
            std::string method, path;
            line >> method >> path;
            bool ok = false;
            if (path.rfind("/set", 0) == 0) {
                const std::string id = QueryParam(path, "id"), v = QueryParam(path, "v");
                if (!id.empty() && !v.empty()) WebSet(d, size_t(std::strtoul(id.c_str(), nullptr, 10)), std::strtod(v.c_str(), nullptr));
                Reply(fd, "application/json", StateJson(d, ok));
            } else if (path.rfind("/meters", 0) == 0) {
                Reply(fd, "application/json", MetersJson(d));
            } else if (path.rfind("/state", 0) == 0) {
                Reply(fd, "application/json", StateJson(d, ok));
            } else {
                Reply(fd, "text/html; charset=utf-8", kPanelHtml);
            }
        }
        close(fd);
    }
}

void Usage() {
    std::printf(
        "konnekt-probe - TC Electronic Desktop Konnekt 6 controls over FireWire (macOS 10.14 and older)\n\n"
        "  konnekt-probe list                          list FireWire devices\n"
        "  konnekt-probe dump                          read and show every control\n"
        "  konnekt-probe set \"<control>\" <value>       change one control, then read it back\n"
        "                                              e.g. set \"Master Level Backlight\" off\n"
        "                                                   set \"Speaker Dim Level\" -20\n"
        "                                                   set \"Headphone Source\" daw\n"
        "  konnekt-probe meters                        live meters (Ctrl+C to stop)\n"
        "  konnekt-probe snapshot <file>               save the register area to a file\n"
        "  konnekt-probe diff <before> <after>         show the registers that changed\n"
        "  konnekt-probe raw-read <hex offset> [count] read quadlets relative to the Konnekt base\n"
        "  konnekt-probe panel [port]                  control panel in the browser (default port 8765)\n");
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { Usage(); return 1; }
    const std::string cmd = argv[1];
    if (cmd == "list") return ListDevices();
    if (cmd == "diff") {
        if (argc != 4) { Usage(); return 1; }
        return Diff(argv[2], argv[3]);
    }

    Device d;
    if (cmd != "dump" && cmd != "set" && cmd != "meters" && cmd != "snapshot" && cmd != "raw-read" && cmd != "panel") { Usage(); return 1; }
    if (!OpenKonnekt(d)) return 1;

    if (cmd == "dump") return Dump(d);
    if (cmd == "meters") return Meters(d);
    if (cmd == "panel") return ServePanel(d, argc > 2 ? std::atoi(argv[2]) : 8765);
    if (cmd == "set") {
        if (argc != 4) { Usage(); return 1; }
        return Set(d, argv[2], argv[3]);
    }
    if (cmd == "snapshot") {
        if (argc != 3) { Usage(); return 1; }
        return Snapshot(d, argv[2]);
    }
    if (cmd == "raw-read") {
        if (argc < 3) { Usage(); return 1; }
        const uint32_t offset = uint32_t(std::strtoul(argv[2], nullptr, 16));
        const uint32_t count = argc > 3 ? uint32_t(std::strtoul(argv[3], nullptr, 10)) : 1;
        return RawRead(d, offset, std::clamp<uint32_t>(count, 1, 128));
    }
    Usage();
    return 1;
}
