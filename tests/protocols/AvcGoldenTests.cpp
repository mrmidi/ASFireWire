// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 ASFireWire Project
//
// AvcGoldenTests.cpp - Golden wire traces of TODAY's AV/C stack behaviour.
//
// Characterizes exact bus writes and sequences for:
// - Duet attach discovery (AVCUnit::Initialize, generic discovery)
// - Duet streaming start/stop (SignalFormat rate control + CMP)
// - Phase 88 attach discovery (AVCUnit::Initialize + BridgeCo inventory)
// - Onyx-i attach discovery (generic discovery against the documented Onyx-i capture)
// - 1814 allowlist enforcement (admitted probes vs refused commands)
// - Generic bus reset recovery (idempotent replay across generations)
// - Generic interim deferral and timeout handling
//
// Captures TODAY's behavior into tests/golden/avc/<device>__<scenario>.trace
// before Phase 2b caller migration.
//
// Regenerate after an intended change: ASFW_UPDATE_GOLDEN=1, then review the diff.

#include <gtest/gtest.h>
#include <latch>
#include <thread>
#include <atomic>

#include "AvcDeviceImages.inc"
#include "RecordingFireWireBus.hpp"
#include "SimulatedAvcUnit.hpp"
#include "WireTrace.hpp"
#include "ExchangeReplayUnit.hpp"
#include "Audio/Controls/AvcControlProjection.hpp"
#include "Audio/Model/Topology/Validate.hpp"
#include "ASFWDriver/Protocols/AVC/Discovery/DiscoverySession.hpp"
#include "ASFWDriver/Protocols/AVC/Graph/DiscoveryGraph.hpp"
#include "ASFWDriver/UserClient/WireFormats/AVCDiscoveryDocument.hpp"
#include "ASFWDriver/Protocols/AVC/Discovery/DiscoveryLog.hpp"
#include "ASFWDriver/UserClient/Handlers/AVCHandler.hpp"
#include "ASFWDriver/UserClient/Handlers/ControlsHandler.hpp"
#include "ASFWDriver/UserClient/WireFormats/ControlSnapshotDocument.hpp"
#include "ASFWDriver/Audio/Controls/AvcControlChange.hpp"
#include "ASFWDriver/Protocols/AVC/IAVCDiscovery.hpp"
#include <DriverKit/IOUserClient.h>
#include <DriverKit/OSData.h>
#include "DuetDescriptorFixture.hpp"
#include "Phase88DescriptorFixtures.hpp"
#include "ASFWDriver/Protocols/AVC/Graph/AvcDeviceGraph.hpp"
#include "FakeTimerScheduler.hpp"

#include "ASFWDriver/Discovery/DeviceRegistry.hpp"
#include "ASFWDriver/Discovery/FWDevice.hpp"
#include "ASFWDriver/Discovery/FWUnit.hpp"

#include "ASFWDriver/Protocols/AVC/AVCUnit.hpp"
#include "ASFWDriver/Audio/Protocols/AVC/AvcAudioConfig.hpp"
#include "ASFWDriver/Audio/Protocols/AVC/AvcControlMapping.hpp"
#include "ASFWDriver/Audio/Protocols/AVC/AvcExtensionInventory.hpp"
#include "ASFWDriver/Protocols/AVC/FCPTransport.hpp"
#include "ASFWDriver/Protocols/AVC/Commands/GeneralCommands.hpp"
#include "ASFWDriver/Protocols/AVC/Core/RateCodes.hpp"

#include "ASFWDriver/Audio/Protocols/Oxford/Apogee/ApogeeDuetProtocol.hpp"
#include "ASFWDriver/Audio/Protocols/Oxford/Apogee/ApogeeDuetDuplex.hpp"

#include "ASFWDriver/Protocols/AVC/CMP/CMPClient.hpp"
#include "ASFWDriver/Bus/IRM/IRMClient.hpp"

#include <algorithm>
#include <cstring>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <regex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ASFW;
using namespace ASFW::AVC;
using namespace ASFW::AVC::Testing;
using namespace ASFW::Protocols::AVC;
using namespace ASFW::Testing;

struct AvcGoldenRigOptions {
    uint64_t guid{0x0003DB0A0000D112ULL};
    uint16_t nodeId{0};
    uint32_t generation{3};
    Discovery::AvcCommandFilterId filter{Discovery::AvcCommandFilterId::Unrestricted};
    bool allowBusResetRetry{false};
    uint32_t timeoutMs{100};
    uint32_t interimTimeoutMs{500};
    uint8_t maxRetries{1};
    /// The extension inventory AVCDiscovery would give this unit.
    AVCUnit::DiscoveryOptions unitOptions{};
};

class AvcGoldenRig {
public:
    explicit AvcGoldenRig(const AvcDeviceImage& image, AvcGoldenRigOptions options = {})
        : options_(options) {
        bus_.SetGeneration(FW::Generation{options_.generation});
        bus_.SetLocalNodeID(FW::NodeId{static_cast<uint8_t>(options_.nodeId == 0 ? 1 : 0)});

        Discovery::ConfigROM rom{};
        rom.bib.guid = options_.guid;
        rom.gen = FW::Generation{options_.generation};
        rom.nodeId = options_.nodeId;
        auto record = routes_.UpsertFromROM(rom, Discovery::LinkPolicy{});
        record.avcCommandFilter = options_.filter;
        device_ = Discovery::FWDevice::Create(record, Discovery::ConfigROM{});
        fwUnit_ = Discovery::FWUnit::Create(device_, 0x400, {});

        avcUnit_ = std::make_shared<AVCUnit>(device_, fwUnit_, routes_, bus_, bus_, timers_,
                                             options_.unitOptions);

        simUnit_ = std::make_unique<SimulatedAvcUnit>(image);
        simUnit_->SetNodeId(FW::NodeId{static_cast<uint8_t>(options_.nodeId)});
        simUnit_->SetGeneration(FW::Generation{options_.generation});

        simUnit_->AttachToBus(bus_, [this](uint16_t srcNode, uint32_t gen, std::span<const uint8_t> payload) {
            if (activeTransport_) {
                activeTransport_->OnFCPResponse(srcNode, gen, payload);
            } else if (avcUnit_) {
                avcUnit_->GetFCPTransportShared()->OnFCPResponse(srcNode, gen, payload);
            }
        });

        // Setup CMP registers and compare-swap locks
        bus_.SetReadResponder([](Async::FWAddress addr, uint32_t) -> std::optional<std::vector<uint8_t>> {
            if (addr.addressHi == 0xFFFF && (addr.addressLo == 0xF0000900 || addr.addressLo == 0xF0000980)) {
                // MPR: 0x80000001 (1 plug)
                return std::vector<uint8_t>{0x80, 0x00, 0x00, 0x01};
            }
            if (addr.addressHi == 0xFFFF && (addr.addressLo == 0xF0000904 || addr.addressLo == 0xF0000984)) {
                // PCR: 0x80000000 (online, 0 connections)
                return std::vector<uint8_t>{0x80, 0x00, 0x00, 0x00};
            }
            return std::nullopt;
        });

        bus_.SetLockResponder([](Async::FWAddress, bool, uint64_t expected, uint64_t) -> std::optional<uint64_t> {
            return expected; // Compare-swap succeeds
        });
    }

    ~AvcGoldenRig() {
        // Every command must follow our write response to the previous answer.
        EXPECT_TRUE(simUnit_->CommandsWhileResponseOpen().empty())
            << simUnit_->CommandsWhileResponseOpen().size()
            << " command(s) written before the previous response was acknowledged";
        if (activeTransport_) {
            activeTransport_->Shutdown();
        }
        if (avcUnit_) {
            avcUnit_->Shutdown();
        }
    }

    void SetActiveTransport(std::shared_ptr<Protocols::AVC::FCPTransport> transport) {
        activeTransport_ = std::move(transport);
    }

    [[nodiscard]] RecordingFireWireBus& Bus() noexcept { return bus_; }
    [[nodiscard]] FakeTimerScheduler& Timers() noexcept { return timers_; }
    /// Run the work queued for after the receive handler: FCP delivers each
    /// response once our write response to it is out (FCPTransport::OnFCPResponse).
    void Settle() { timers_.Advance(0); }
    [[nodiscard]] Discovery::DeviceRegistry& Routes() noexcept { return routes_; }
    [[nodiscard]] std::shared_ptr<AVCUnit> Unit() noexcept { return avcUnit_; }
    [[nodiscard]] Protocols::AVC::FCPTransport& Transport() noexcept {
        return activeTransport_ ? *activeTransport_ : *avcUnit_->GetFCPTransportShared();
    }
    /// The transport as family code receives it: owned.
    [[nodiscard]] std::shared_ptr<Protocols::AVC::FCPTransport> TransportShared() noexcept {
        return activeTransport_ ? activeTransport_ : avcUnit_->GetFCPTransportShared();
    }
    [[nodiscard]] SimulatedAvcUnit& Sim() noexcept { return *simUnit_; }

    [[nodiscard]] Discovery::DeviceRouteToken Route() const {
        return routes_.CurrentRoute(options_.guid).value_or(Discovery::DeviceRouteToken{});
    }

    void Mark(std::string_view line) { bus_.Trace().Add(line); }

    void ExpectGolden(std::string_view scenario) {
        std::string relPath = "avc/" + std::string(scenario) + ".trace";
        ::ASFW::Testing::ExpectMatchesGolden(bus_.Trace(), relPath);
    }

private:
    AvcGoldenRigOptions options_;
    RecordingFireWireBus bus_;
    FakeTimerScheduler timers_;
    Discovery::DeviceRegistry routes_;
    std::shared_ptr<Discovery::FWDevice> device_;
    std::shared_ptr<Discovery::FWUnit> fwUnit_;
    std::shared_ptr<AVCUnit> avcUnit_;
    std::shared_ptr<Protocols::AVC::FCPTransport> activeTransport_;
    std::unique_ptr<SimulatedAvcUnit> simUnit_;
};

// Documented Onyx-i Oxford image (AV/C EXTENDED STREAM FORMAT INFORMATION):
// 8ch capture, 2ch playback, 44.1/48/88.2/96 kHz, compound AM824, 0 MIDI.
namespace OnyxiData {

// Index 0: 44.1 kHz (code 0x03)
inline constexpr uint8_t kCmd_0[] = {0x01, 0xFF, 0xBF, 0xC1, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0x00};
inline constexpr uint8_t kResp_0[] = {0x0C, 0xFF, 0xBF, 0xC1, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00,
                                      0x90, 0x40, 0x03, 0x00, 0x01, 0x08, 0x06};

// Index 1: 48 kHz (code 0x04)
inline constexpr uint8_t kCmd_1[] = {0x01, 0xFF, 0xBF, 0xC1, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0x01};
inline constexpr uint8_t kResp_1[] = {0x0C, 0xFF, 0xBF, 0xC1, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x01,
                                      0x90, 0x40, 0x04, 0x00, 0x01, 0x08, 0x06};

// Index 2: 88.2 kHz (code 0x05)
inline constexpr uint8_t kCmd_2[] = {0x01, 0xFF, 0xBF, 0xC1, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0x02};
inline constexpr uint8_t kResp_2[] = {0x0C, 0xFF, 0xBF, 0xC1, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x02,
                                      0x90, 0x40, 0x05, 0x00, 0x01, 0x08, 0x06};

// Index 3: 96 kHz (code 0x0A)
inline constexpr uint8_t kCmd_3[] = {0x01, 0xFF, 0xBF, 0xC1, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0x03};
inline constexpr uint8_t kResp_3[] = {0x0C, 0xFF, 0xBF, 0xC1, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x03,
                                      0x90, 0x40, 0x0A, 0x00, 0x01, 0x08, 0x06};

// Index 4: End of list (Rejected)
inline constexpr uint8_t kCmd_4[] = {0x01, 0xFF, 0xBF, 0xC1, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0x04};
inline constexpr uint8_t kResp_4[] = {0x0A, 0xFF, 0xBF, 0xC1, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0x04};

inline constexpr AvcExchangeRecord kRecords[] = {
    {"stream_format_idx_0", kCmd_0, kResp_0, 0x0C, 5000U, true},
    {"stream_format_idx_1", kCmd_1, kResp_1, 0x0C, 5000U, true},
    {"stream_format_idx_2", kCmd_2, kResp_2, 0x0C, 5000U, true},
    {"stream_format_idx_3", kCmd_3, kResp_3, 0x0C, 5000U, true},
    {"stream_format_idx_4", kCmd_4, kResp_4, 0x0A, 5000U, true},
};

inline constexpr AvcDeviceImage kOnyxi{
    .key = "onyxi",
    .modelName = "Onyx-i",
    .vendorName = "Mackie",
    .guid = 0x000FF20400000000ULL,
    .nodeId = 0U,
    .generation = 1U,
    .driverVersion = "0.3.1",
    .capturedAt = "2026-08-17T00:00:00.000000+00:00",
    .records = kRecords,
};

} // namespace OnyxiData

} // namespace

// Attach must send only frames the device was captured answering, or frames a
// reference stack sends that the capture lacks (each listed with its source).
// The simulator answers any other frame NOT IMPLEMENTED, which hides frames a
// real device may never answer at all: a bare UNIT INFO wedged a Phase 88.
struct UncapturedFrame {
    const char* hexPattern;  // regex over the lowercase hex frame
    const char* source;
};

void ExpectOnlyMeasuredFrames(const SimulatedAvcUnit& sim, std::span<const UncapturedFrame> allowed) {
    for (const auto& frame : sim.UnmeasuredCommands()) {
        std::string hex;
        for (const auto byte : frame) {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%02x", byte);
            hex += buf;
        }
        const bool known = std::ranges::any_of(allowed, [&hex](const UncapturedFrame& entry) {
            return std::regex_match(hex, std::regex(entry.hexPattern));
        });
        if (!known) {
            ADD_FAILURE() << "attach sent a frame the device was never captured answering: " << hex;
        }
    }
}

// OPEN DESCRIPTOR (read) on the unit: Apple's stack sends it
// (FireBug trace tools/pydice/isitduet.txt:112).
constexpr UncapturedFrame kAppleUnitOpenDescriptor{"00ff088001ff0000", "Apple, isitduet.txt:112"};

constexpr UncapturedFrame kDuetUncaptured[] = {
    kAppleUnitOpenDescriptor,
    // Phase 4 now collects lists for all inventoried audio plugs, routing,
    // and descriptor-advertised control STATUS. Codec layouts are cross-checked
    // with ta1394 stream-format lib.rs:785-1060, FFADO avc_signal_source.cpp:125-171,
    // and ta1394 audio lib.rs:820-862; these are reference-backed, not HW evidence.
    {"0108(bf|2f)c1.*", "ta1394 stream-format lib.rs:785-1060"},
    {"01ff1afffffe(ff|08|60)..", "TA 2002010 Figure 7.7, Table C.1; FFADO avc_signal_source.cpp:125-171"},
    {"(01|02)08b8(80|81).*", "ta1394 audio lib.rs:280-350,820-862"},
    {"02ff1a0f.*", "TA 2002010 Figure 7.1, Apple QuerySyncPlugReconnect 0x10f18, FFADO avc_signal_source.cpp (resultStatus & 0xF)"},

    // Music subunit status descriptor OPEN and READ: Apple, isitduet.txt:157,168.
    {"0060088001ff0000", "Apple, isitduet.txt:157"},
    {"00600980ff0000800+", "Apple, isitduet.txt:168"},
    // Audio subunit identifier OPEN: captured on the Phase 88, not on the Duet.
    {"0008080001ff0000", "Phase 88 descriptor capture"},
    // Audio subunit plug formats: FFADO avc_plug.cpp:231-249 asks every plug.
    {"0108(bf|2f)c0.*", "FFADO avc_plug.cpp:231"},
};

constexpr UncapturedFrame kPhase88Uncaptured[] = {
    kAppleUnitOpenDescriptor,
    // Phase 4 now collects lists for all inventoried audio plugs, routing,
    // and descriptor-advertised control STATUS. Codec layouts are cross-checked
    // with ta1394 stream-format lib.rs:785-1060, FFADO avc_signal_source.cpp:125-171,
    // and ta1394 audio lib.rs:820-862; these are reference-backed, not HW evidence.
    {"0108(bf|2f)c1.*", "ta1394 stream-format lib.rs:785-1060"},
    {"01ff1afffffe(ff|08|60)..", "TA 2002010 Figure 7.7, Table C.1; FFADO avc_signal_source.cpp:125-171"},
    {"(01|02)08b8(80|81).*", "ta1394 audio lib.rs:280-350,820-862"},
    {"02ff1a0f.*", "TA 2002010 Figure 7.1, Apple QuerySyncPlugReconnect 0x10f18, FFADO avc_signal_source.cpp (resultStatus & 0xF)"},

    // Audio subunit plug formats, 0x2F only: FFADO avc_plug.cpp:231-249 with
    // avc_extended_stream_format.cpp:296.
    {"01082fc0.*", "FFADO avc_plug.cpp:231"},
    // BridgeCo EXTENDED PLUG INFO, section type (info type 0x07) per cluster:
    // Linux bebob_command.c:214-227, bebob_stream.c:298.
    {"01ff02c00[01]000000ff07..00", "Linux bebob_command.c:214"},
};

using Reply = ASFW::AVC::Expected<ASFW::AVC::Response>;

// A frame given as wire bytes: ctype, address, opcode, operands.
ASFW::AVC::CommandFrame FrameOf(std::span<const uint8_t> bytes) {
    return *ASFW::AVC::CommandFrame::Make(static_cast<CommandType>(bytes[0] & 0x0F),
                                          ASFW::AVC::SubunitAddress::FromByte(bytes[1]),
                                          static_cast<ASFW::AVC::Opcode>(bytes[2]), bytes.subspan(3));
}

// nullopt for a response, else the error the engine reported.
std::optional<ASFW::AVC::AvcErrorKind> KindOf(const Reply& reply) {
    return reply ? std::nullopt : std::optional<ASFW::AVC::AvcErrorKind>{reply.error().kind};
}

TEST(AvcGoldenTests, ChainedCommandsDoNotGrowTheStack) {
    // Every completion submits the next command, and the simulated unit answers
    // inside the write -- as a bus reset fails every remaining command inside
    // Submit on hardware. FCPTransport must run each completion after the
    // previous one returned, not inside it: nested, a 227-command Phase 88
    // attach overflowed the stack under ASan, and this chain overflows it
    // without ASan (about 4 KB per command).
    AvcGoldenRig rig(kDuet);
    constexpr int kCommands = 2000;
    int answered = 0;
    uintptr_t lowest = UINTPTR_MAX;
    uintptr_t highest = 0;
    std::function<void()> next = [&] {
        rig.Unit()->Status(Cmd::UnitInfoCommand{}, [&](Expected<Cmd::UnitInfo> reply) {
            int marker = 0;
            const auto here = reinterpret_cast<uintptr_t>(&marker);
            lowest = std::min(lowest, here);
            highest = std::max(highest, here);
            if (reply) {
                ++answered;
            }
            if (answered < kCommands && reply) {
                next();
            }
        });
    };
    next();
    rig.Settle();
    EXPECT_EQ(answered, kCommands);
    EXPECT_LT(highest - lowest, 64U * 1024U) << "completions nest: the stack grows with each command";
}

// Controls (FW-204): a real discovery graph projects into a topology that
// validates, whose state is legal, and whose every binding addresses a feature
// channel the graph actually reported.
static void ExpectValidControlProjection(const ASFW::Protocols::AVC::Graph::DeviceGraph& graph,
                                         size_t expectedParameters) {
    namespace AM = ASFW::AudioModel;
    const auto model = ASFW::Audio::Controls::ProjectAvcControls(graph, 1);
    const auto structural = AM::validate(model.topology);
    ASSERT_TRUE(structural.has_value()) << structural.error().message;
    const auto state = AM::validateState(model.topology, model.state);
    ASSERT_TRUE(state.has_value()) << state.error().message;
    EXPECT_EQ(model.topology.parameters.size(), expectedParameters);
    EXPECT_EQ(model.bindings.size(), expectedParameters);
    for (const auto& binding : model.bindings) {
        EXPECT_TRUE(std::ranges::any_of(graph.featureChannels, [&](const auto& channel) {
            return channel.subunit == binding.subunit && channel.block == binding.block &&
                   channel.channel == binding.channel;
        })) << "binding without a feature channel: token " << binding.Token();
    }
    const auto routers = std::ranges::count_if(model.topology.nodes, [](const auto& node) {
        return std::holds_alternative<AM::RouterNode>(node.body);
    });
    const auto selectors = std::ranges::count_if(graph.controls, [&](const auto& block) {
        if (block.type != ASFW::Protocols::AVC::Descriptors::AudioFunctionBlockType::kSelector) return false;
        for (const auto& info : graph.selectors)
            if (info.audioSubunitId == block.audioSubunitId && info.functionBlockId == block.id)
                return !info.declaredInputs.empty();
        return !block.inputSources.empty();
    });
    EXPECT_EQ(routers, selectors);
    std::printf("[controls] %zu parameters, %zu bindings, %td routers\n",
                model.topology.parameters.size(), model.bindings.size(), routers);
}

// ============================================================================
// 1. Duet Attach Discovery
// ============================================================================

TEST(AvcGoldenTests, DuetAttachDiscovery) {
    AvcGoldenRigOptions opts;
    opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kNone);
    AvcGoldenRig rig(kDuet, opts);

    // Attach as AVCDiscovery runs it: generic discovery, then the Oxford
    // stream-format lists in both directions.
    std::vector<uint8_t> audioIdentifier;
    for (size_t i = 0; i < Fixtures::kDuetAudioIdentifierHex.size(); i += 2)
        audioIdentifier.push_back(static_cast<uint8_t>(std::stoul(Fixtures::kDuetAudioIdentifierHex.substr(i, 2), nullptr, 16)));
    rig.Sim().SetDescriptor(0x08, {0x00}, std::move(audioIdentifier));
    rig.Mark("## AVCUnit::Initialize + Oxford inventory");
    bool initOk = false;
    rig.Unit()->Initialize([&](bool ok) { initOk = ok; });
    rig.Settle();
    EXPECT_TRUE(initOk);
    EXPECT_EQ(rig.Unit()->GetDiscoveryStatus(), Protocols::AVC::AVCDiscoveryStatus::Completed);

    rig.ExpectGolden("duet__phase4_attach_discovery");
    ExpectOnlyMeasuredFrames(rig.Sim(), kDuetUncaptured);
    ASSERT_NE(rig.Unit()->GetDiscoveredGraph(), nullptr);
    // The Duet has no AV/C feature blocks: its controls are Apogee vendor commands.
    ExpectValidControlProjection(*rig.Unit()->GetDiscoveredGraph(), 0);
}

TEST(AvcGoldenTests, DescriptorGraphSelectsRoutedStreamsAndValidatesGeometry) {
    AvcGoldenRig rig(kDuet);
    std::vector<uint8_t> descriptor;
    const auto& hex = Fixtures::kDuetMusicStatusHex;
    for (size_t i = 0; i < hex.size(); i += 2)
        descriptor.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    rig.Sim().SetDescriptor(0x60, {0x80}, std::move(descriptor));
    // Playback source unit ISO 0 -> Music destination 0; capture comes from
    // Music source 1, deliberately not the descriptor's first source.
    rig.Sim().SetResponseOverride({0x01,0xff,0x1a,0xff,0xff,0xfe,0x60,0x00},
        {0x0c,0xff,0x1a,0xff,0xff,0x00,0x60,0x00});
    rig.Sim().SetResponseOverride({0x01,0xff,0x1a,0xff,0xff,0xfe,0xff,0x00},
        {0x0c,0xff,0x1a,0xff,0x60,0x01,0xff,0x00});
    for (uint8_t direction = 0; direction < 2; ++direction) {
        for (uint8_t plug = 0; plug < 2; ++plug) {
            rig.Sim().SetResponseOverride({0x01,0x60,0xbf,0xc0,direction,0x01,plug,0xff,0xff,0xff},
                {0x0c,0x60,0xbf,0xc0,direction,0x01,plug,0xff,0xff,0x00,0x90,0x40,0x03,0x00,0x01,0x02,0x06});
        }
    }
    bool done = false;
    rig.Unit()->Initialize([&](bool ok) { done = ok; });
    rig.Settle();
    ASSERT_TRUE(done);
    const auto graph = rig.Unit()->GetDiscoveredGraph();
    ASSERT_TRUE(graph);
    EXPECT_EQ(graph->playback.subunitPlugId, 0);
    EXPECT_EQ(graph->capture.subunitPlugId, 1);
    EXPECT_EQ(graph->capture.channelNames[0], "Analog Out 1");
    EXPECT_EQ(graph->playback.dataBlockSize, 2);
    EXPECT_EQ(graph->capture.currentSampleRate, 48000); // Unit signal STATUS is authoritative.
    EXPECT_EQ(graph->capture.slotMapValidation, Graph::SlotMapValidation::kValidated);
}

// ============================================================================
// 2. Duet Streaming Start / Stop
// ============================================================================

TEST(AvcGoldenTests, DuetStreamingStartStop) {
    AvcGoldenRig rig(kDuet);

    rig.Mark("## SignalFormat::QueryOutputPlug0");
    Cmd::PlugSignalFormatCommand queryCmd{
        .operands = {
            .direction = Cmd::PlugSignalDirection::kOutput,
            .plugId = 0,
            .query = Cmd::SignalFormatQuery::kAllWildcard,
        }
    };
    bool queryDone = false;
    rig.Unit()->Status(queryCmd, [&](Expected<Cmd::PlugSignalFormat> res) {
        queryDone = true;
        EXPECT_TRUE(res.has_value());
    });
    rig.Settle();
    EXPECT_TRUE(queryDone);

    rig.Mark("## SignalFormat::Set44100");
    rig.Sim().SetResponseOverride(
        {0x00, 0xFF, 0x18, 0x00, 0x90, 0x01, 0xFF, 0xFF},
        {0x09, 0xFF, 0x18, 0x00, 0x90, 0x01, 0xFF, 0xFF});
    Cmd::PlugSignalFormatCommand setCmd44{
        .operands = {
            .direction = Cmd::PlugSignalDirection::kOutput,
            .plugId = 0,
            .format = Cmd::Am824SignalFormat(0, CipSfc::k44100),
        }
    };
    bool set44Done = false;
    rig.Unit()->Control(setCmd44, [&](Expected<Cmd::PlugSignalFormat> res) {
        set44Done = true;
        EXPECT_TRUE(res.has_value());
    });
    rig.Settle();
    EXPECT_TRUE(set44Done);

    rig.Mark("## SignalFormat::Set48000");
    rig.Sim().SetResponseOverride(
        {0x00, 0xFF, 0x18, 0x00, 0x90, 0x02, 0xFF, 0xFF},
        {0x09, 0xFF, 0x18, 0x00, 0x90, 0x02, 0xFF, 0xFF});
    Cmd::PlugSignalFormatCommand setCmd48{
        .operands = {
            .direction = Cmd::PlugSignalDirection::kOutput,
            .plugId = 0,
            .format = Cmd::Am824SignalFormat(0, CipSfc::k48000),
        }
    };
    bool set48Done = false;
    rig.Unit()->Control(setCmd48, [&](Expected<Cmd::PlugSignalFormat> res) {
        set48Done = true;
        EXPECT_TRUE(res.has_value());
    });
    rig.Settle();
    EXPECT_TRUE(set48Done);

    rig.Mark("## ApogeeDuetDuplex::ProgramRx");
    IRM::IRMClient irm(rig.Bus());
    CMP::CMPClient cmp(rig.Bus(), rig.Bus(), rig.Routes());
    Audio::Oxford::Apogee::ApogeeDuetProtocol protocol(
        rig.Bus(), rig.Bus(), rig.Route(), &rig.Routes(), &irm, &cmp);
    protocol.UpdateRuntimeContext(rig.Route(), rig.TransportShared());
    auto& duplex = protocol.Duplex();

    bool rxDone = false;
    duplex.ProgramRx([&](IOReturn status, Audio::DuplexStageResult) {
        rxDone = true;
        EXPECT_EQ(status, kIOReturnSuccess);
    });
    rig.Settle();
    EXPECT_TRUE(rxDone);

    rig.Mark("## ApogeeDuetDuplex::ProgramTxAndEnable");
    bool txDone = false;
    duplex.ProgramTxAndEnableDuplex([&](IOReturn status, Audio::DuplexStageResult) {
        txDone = true;
        EXPECT_EQ(status, kIOReturnSuccess);
    });
    rig.Settle();
    EXPECT_TRUE(txDone);

    rig.Mark("## ApogeeDuetDuplex::StopDuplex");
    EXPECT_EQ(duplex.StopDuplex(), kIOReturnSuccess);

    rig.ExpectGolden("duet__streaming_start_stop");
}

// ============================================================================
// 3. Phase 88 Attach Discovery
// ============================================================================

TEST(AvcGoldenTests, Phase88AttachDiscovery) {
    AvcGoldenRigOptions opts;
    opts.guid = kPhase88.guid;
    opts.nodeId = static_cast<uint16_t>(kPhase88.nodeId);
    opts.generation = kPhase88.generation;
    opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kBridgeCo);
    AvcGoldenRig rig(kPhase88, opts);
    // The device's own descriptors and its unit ISO output 0 source (captured
    // 2026-09-28): the attach image predates descriptor capture.
    rig.Sim().SetDescriptor(0x60, {0x80}, Fixtures::Phase88MusicStatus());
    rig.Sim().SetDescriptor(0x60, {0x00}, Fixtures::kPhase88MusicIdentifier);
    rig.Sim().SetDescriptor(0x08, {0x00}, Fixtures::kPhase88AudioIdentifier);
    rig.Sim().SetDescriptor(0x08, {0x10, 0x18, 0x00}, Fixtures::kPhase88TextRoot);
    rig.Sim().SetDescriptor(0x08, {0x10, 0x18, 0x01}, Fixtures::kPhase88TextChild);
    rig.Sim().SetResponseOverride({0x01, 0xFF, 0x1A, 0xFF, 0xFF, 0xFE, 0xFF, 0x00},
                                  {0x0C, 0xFF, 0x1A, 0x10, 0x60, 0x00, 0xFF, 0x00});

    // Attach as AVCDiscovery runs it: generic discovery, then the BridgeCo
    // inventory, before the discovery status completes.
    rig.Mark("## AVCUnit::Initialize + BridgeCo inventory");
    bool initOk = false;
    rig.Unit()->Initialize([&](bool ok) { initOk = ok; });
    rig.Settle();
    EXPECT_TRUE(initOk);
    EXPECT_EQ(rig.Unit()->GetDiscoveryStatus(), Protocols::AVC::AVCDiscoveryStatus::Completed);

    // The live BridgeCo formations size both streams at the current 48 kHz,
    // over the music subunit's own (stale) capture format.
    const auto graph = rig.Unit()->GetDiscoveredGraph();
    ASSERT_NE(graph, nullptr);
    EXPECT_EQ(graph->playback.channelCount, 10U);
    EXPECT_EQ(graph->playback.dataBlockSize, 11U);
    EXPECT_EQ(graph->capture.channelCount, 10U);
    EXPECT_EQ(graph->captureAudioChannels.size(), 10U);
    const auto mixerMaster = std::ranges::find_if(graph->controls, [](const auto& block) {
        return block.type == ASFW::Protocols::AVC::Descriptors::AudioFunctionBlockType::kFeature && block.id == 1;
    });
    ASSERT_NE(mixerMaster, graph->controls.end());
    EXPECT_TRUE(IsAvcOutputMaster(*graph, *mixerMaster));
    // Captured 2026-09-28 Phase 88 descriptors: 7 confirmed feature volume/mute values.
    ExpectValidControlProjection(*graph, 7);
    for (const auto& block : graph->controls)
        if (block.type == ASFW::Protocols::AVC::Descriptors::AudioFunctionBlockType::kFeature && block.id != 1)
            EXPECT_FALSE(IsAvcOutputMaster(*graph, block));
    EXPECT_EQ(graph->capture.dataBlockSize, 11U);
    EXPECT_EQ(graph->playback.currentSampleRate, 48000U);
    EXPECT_EQ(graph->capture.currentSampleRate, 48000U);
    EXPECT_EQ(graph->playback.supportedSampleRates.size(), 5U);
    // Planar playback block, as the BridgeCo channel positions also say.
    constexpr uint8_t kPlanar[]{1, 6, 2, 7, 3, 8, 4, 9, 0, 5};
    for (uint32_t channel = 0; channel < 10; ++channel) {
        EXPECT_EQ(graph->playback.slotMap.SlotFor(channel), kPlanar[channel]) << "channel " << channel;
    }
    // Labels from the source plugs' audio info blocks, per music plug
    // (TA 2001007 Table 6.2): capture reads source plug 0's list; playback takes
    // the label of the output each channel is routed to (source plugs 1 and 2).
    ASSERT_EQ(graph->capture.channelNames.size(), 10U);
    EXPECT_EQ(graph->capture.channelNames[0], "Line_1/2 left PHASE88 FW");
    EXPECT_EQ(graph->capture.channelNames[1], "Line_1/2 right PHASE88 FW");
    EXPECT_EQ(graph->capture.channelNames[9], "SPDIF right PHASE88 FW");
    ASSERT_EQ(graph->playback.channelNames.size(), 10U);
    EXPECT_EQ(graph->playback.channelNames[0], "Multichannel 1 PHASE88 FW");
    EXPECT_EQ(graph->playback.channelNames[7], "Multichannel 8 PHASE88 FW");
    EXPECT_EQ(graph->playback.channelNames[8], "SPDIF/AC3 left PHASE88 FW");
    EXPECT_EQ(graph->playback.channelNames[9], "SPDIF/AC3 right PHASE88 FW");

    // What CoreAudio is offered: the one rate the device starts at.
    DeviceProfiles::Audio::StaticAudioEndpointPlan plan{};
    plan.profileBuilder = DeviceProfiles::Audio::ProfileBuilderId::TerraTecPhase88;
    plan.streamTraits.wire.forcedStreamMode = DeviceProfiles::Audio::ForcedStreamMode::Blocking;
    const auto config = BuildGraphAudioConfig(
        {.guid = kPhase88.guid, .vendorId = 0x000AAC, .modelId = 3, .modelName = "PHASE 88 Rack FW"},
        plan, *graph);
    ASSERT_TRUE(config.has_value());
    EXPECT_EQ(config->sampleRates, std::vector<uint32_t>{48000U});
    EXPECT_EQ(config->currentSampleRate, 48000U);
    EXPECT_EQ(config->inputChannelCount, 10U);
    EXPECT_EQ(config->outputChannelCount, 10U);
    ASSERT_EQ(config->playbackStreams.size(), 1U);
    EXPECT_EQ(config->playbackStreams[0].am824Slots, 11U);
    EXPECT_EQ(config->playbackStreams[0].pcmSlotMap.SlotFor(0), 1U);
    EXPECT_EQ(config->streamMode, Audio::Model::StreamMode::kBlocking);

    rig.ExpectGolden("phase88__phase4_attach_discovery");
    ExpectOnlyMeasuredFrames(rig.Sim(), kPhase88Uncaptured);
}

TEST(AvcGoldenTests, Phase88GeometryWithoutAnyDescriptorComesFromBridgeCoFormations) {
    // No descriptor answers at all: formations and the current signal format
    // still give both streams' geometry, rates and the BridgeCo slot map.
    AvcGoldenRigOptions opts;
    opts.guid = kPhase88.guid;
    opts.nodeId = static_cast<uint16_t>(kPhase88.nodeId);
    opts.generation = kPhase88.generation;
    opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kBridgeCo);
    AvcGoldenRig rig(kPhase88, opts);
    bool initOk = false;
    rig.Unit()->Initialize([&](bool ok) { initOk = ok; });
    rig.Settle();
    ASSERT_TRUE(initOk);
    const auto snapshot = rig.Unit()->GetDiscoverySnapshot();
    ASSERT_TRUE(snapshot);
    EXPECT_TRUE(std::none_of(snapshot->contents.begin(), snapshot->contents.end(),
                             [](const auto& c) { return c.music.has_value(); }));
    const auto graph = rig.Unit()->GetDiscoveredGraph();
    ASSERT_NE(graph, nullptr);
    for (const auto* stream : {&graph->playback, &graph->capture}) {
        EXPECT_EQ(stream->channelCount, 10U);
        EXPECT_EQ(stream->dataBlockSize, 11U);
        EXPECT_EQ(stream->currentSampleRate, 48000U);
        EXPECT_EQ(stream->supportedSampleRates.size(), 5U);
    }
    // The attach image holds no BridgeCo channel-position answers, so the
    // inventory reports no map and the stream keeps the identity layout; the
    // graph uses exactly what the inventory reported, never a guess.
    EXPECT_EQ(graph->playback.slotMap, snapshot->extension.playback.pcmSlots);
    EXPECT_EQ(graph->capture.slotMap, snapshot->extension.capture.pcmSlots);
    // A different-width rate remains a real capability even though the
    // current single-rate endpoint must not publish that shape yet.
    auto changed = *snapshot;
    changed.extension.capture.formations.clear();
    ASSERT_TRUE(changed.extension.capture.formations.push_back({48000, 10, 1}));
    ASSERT_TRUE(changed.extension.capture.formations.push_back({96000, 6, 1}));
    const auto rateGraph = Graph::BuildDiscoveryGraph(changed, "Phase 88");
    ASSERT_EQ(rateGraph.capture.formations.size(), 2U);
    EXPECT_EQ(rateGraph.capture.formations[1].sampleRateHz, 96000U);
    EXPECT_EQ(rateGraph.capture.formations[1].pcmChannels, 6U);
    EXPECT_EQ(rateGraph.capture.formations[1].dataBlockSize, 7U);
    EXPECT_EQ(rateGraph.capture.supportedSampleRates, (std::vector<uint32_t>{48000}));
    EXPECT_EQ(rateGraph.capture.channelCount, 10U);
    // Frame admission is pinned by Phase88AttachDiscovery; here the descriptor
    // OPENs are refused by the image rather than answered from a capture.
}


// ============================================================================
// Export -> replay -> same contents and graph (phase 4.5)
// ============================================================================

namespace ReplayChecks {
namespace E = ASFW::AVC::DiscoveryEngine;

/// Replay through the same session/reducer, with the same chip inventory as
/// attach (the hook takes IAvcUnit, so it runs against the recorded unit).
E::SnapshotLease Replay(const std::shared_ptr<AVCUnit>& unit, AvcExtensionInventory inventory,
                        ExchangeReplayUnit*& replayOut, std::unique_ptr<ExchangeReplayUnit>& owner) {
    const auto original = unit->GetDiscoverySnapshot();
    owner = std::make_unique<ExchangeReplayUnit>(unit->CopyExchangeLog(), original->route.guid,
                                                 FW::NodeId{static_cast<uint8_t>(original->route.nodeId)},
                                                 original->route.generation);
    owner->SetStreamFormatOpcodePolicy(unit->GetStreamFormatOpcodePolicy());
    replayOut = owner.get();
    E::SnapshotLease replayed;
    const auto options = DiscoveryOptionsFor(inventory);
    auto* recorded = owner.get();
    E::Session::Extension extension;
    if (options.extensionInventory) {
        extension = [recorded, run = options.extensionInventory](E::SnapshotLease discovered, std::function<void(E::ExtensionFacts)> done) {
            run(*recorded, std::move(discovered), std::move(done));
        };
    }
    auto session = E::Session::Create(*owner, original->session, [&](E::SnapshotLease r) { replayed = std::move(r); },
                                      std::move(extension));
    session->Start();
    return replayed;
}

void ExpectSameContents(const E::DiscoverySnapshot& a, const E::DiscoverySnapshot& b) {
    EXPECT_EQ(a.complete, b.complete);
    EXPECT_EQ(a.unit.subunits, b.unit.subunits);
    ASSERT_EQ(a.plugs.size(), b.plugs.size());
    for (size_t i = 0; i < a.plugs.size(); ++i) {
        const auto& x = a.plugs[i]; const auto& y = b.plugs[i];
        EXPECT_EQ(x.address, y.address); EXPECT_EQ(x.direction, y.direction); EXPECT_EQ(x.id.value, y.id.value);
        EXPECT_EQ(x.current.has_value(), y.current.has_value());
        if (x.current && y.current) EXPECT_TRUE(std::ranges::equal(x.current->Raw(), y.current->Raw()));
        ASSERT_EQ(x.formations.size(), y.formations.size()) << "plug " << i;
        for (size_t f = 0; f < x.formations.size(); ++f)
            EXPECT_TRUE(std::ranges::equal(x.formations[f].Raw(), y.formations[f].Raw()));
        EXPECT_EQ(x.route.has_value(), y.route.has_value());
    }
    ASSERT_EQ(a.descriptors.size(), b.descriptors.size());
    for (size_t i = 0; i < a.descriptors.size(); ++i) EXPECT_EQ(a.descriptors[i].bytes, b.descriptors[i].bytes);
    EXPECT_EQ(a.features.size(), b.features.size());
    EXPECT_EQ(a.selectors.size(), b.selectors.size());
    EXPECT_EQ(a.confirmedClockRoutes.size(), b.confirmedClockRoutes.size());
    for (const auto& [x, y] : {std::pair{&a.extension.playback, &b.extension.playback},
                               std::pair{&a.extension.capture, &b.extension.capture}}) {
        EXPECT_EQ(x->formations, y->formations);
        EXPECT_EQ(x->pcmSlots, y->pcmSlots);
        EXPECT_EQ(x->currentRateHz, y->currentRateHz);
    }
}

void ExpectSameGraph(const Graph::DeviceGraph& a, const Graph::DeviceGraph& b) {
    for (const auto& [x, y] : {std::pair{&a.playback, &b.playback}, std::pair{&a.capture, &b.capture}}) {
        EXPECT_EQ(x->channelCount, y->channelCount);
        EXPECT_EQ(x->dataBlockSize, y->dataBlockSize);
        EXPECT_EQ(x->currentSampleRate, y->currentSampleRate);
        EXPECT_EQ(x->supportedSampleRates, y->supportedSampleRates);
        EXPECT_EQ(x->slotMap, y->slotMap);
        EXPECT_EQ(x->channelNames, y->channelNames);
    }
    EXPECT_EQ(a.clockSources.size(), b.clockSources.size());
    EXPECT_EQ(a.selectors.size(), b.selectors.size());
}
} // namespace ReplayChecks

TEST(AvcGoldenTests, DuetExchangeLogReplaysToTheSameContentsAndGraph) {
    AvcGoldenRigOptions opts;
    opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kNone);
    AvcGoldenRig rig(kDuet, opts);
    std::vector<uint8_t> audioIdentifier(Fixtures::kDuetAudioIdentifierBytes.begin(), Fixtures::kDuetAudioIdentifierBytes.end());
    rig.Sim().SetDescriptor(0x08, {0x00}, std::move(audioIdentifier));
    bool ok = false;
    rig.Unit()->Initialize([&](bool done) { ok = done; });
    rig.Settle();
    ASSERT_TRUE(ok);
    const auto original = rig.Unit()->GetDiscoverySnapshot();
    ExchangeReplayUnit* replay = nullptr;
    std::unique_ptr<ExchangeReplayUnit> owner;
    const auto replayed = ReplayChecks::Replay(rig.Unit(), AvcExtensionInventory::kNone, replay, owner);
    ASSERT_TRUE(replayed);
    EXPECT_TRUE(replay->Unmatched().empty()) << "replay sent a frame the capture never saw";
    EXPECT_EQ(replay->Unused(), 0U) << "part of the capture was never replayed";
    EXPECT_GT(replay->Replayed(), 40U);
    ReplayChecks::ExpectSameContents(*original, *replayed);
    ReplayChecks::ExpectSameGraph(Graph::BuildDiscoveryGraph(*original, "Duet"), Graph::BuildDiscoveryGraph(*replayed, "Duet"));
    // This exchange fixture has no Audio-to-Music boundary evidence. A
    // descriptor's limits alone must not invent a playback assignment.
    const auto graph = Graph::BuildDiscoveryGraph(*original, "Duet");
    EXPECT_TRUE(graph.playbackAudioChannels.empty());
    for (const auto& block : graph.controls)
        EXPECT_EQ(PlaceAvcControl(graph, block, 0).scope, static_cast<uint32_t>('ptru'));

}

TEST(AvcGoldenTests, Phase88ExchangeLogReplaysToTheSamePublishedShape) {
    AvcGoldenRigOptions opts;
    opts.guid = kPhase88.guid;
    opts.nodeId = static_cast<uint16_t>(kPhase88.nodeId);
    opts.generation = kPhase88.generation;
    opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kBridgeCo);
    AvcGoldenRig rig(kPhase88, opts);
    rig.Sim().SetDescriptor(0x60, {0x80}, Fixtures::Phase88MusicStatus());
    rig.Sim().SetDescriptor(0x60, {0x00}, Fixtures::kPhase88MusicIdentifier);
    rig.Sim().SetDescriptor(0x08, {0x00}, Fixtures::kPhase88AudioIdentifier);
    rig.Sim().SetDescriptor(0x08, {0x10, 0x18, 0x00}, Fixtures::kPhase88TextRoot);
    rig.Sim().SetDescriptor(0x08, {0x10, 0x18, 0x01}, Fixtures::kPhase88TextChild);
    bool ok = false;
    rig.Unit()->Initialize([&](bool done) { ok = done; });
    rig.Settle();
    ASSERT_TRUE(ok);
    const auto original = rig.Unit()->GetDiscoverySnapshot();
    ExchangeReplayUnit* replay = nullptr;
    std::unique_ptr<ExchangeReplayUnit> owner;
    const auto replayed = ReplayChecks::Replay(rig.Unit(), AvcExtensionInventory::kBridgeCo, replay, owner);
    ASSERT_TRUE(replayed);
    EXPECT_TRUE(replay->Unmatched().empty()) << "replay sent a frame the capture never saw";
    EXPECT_EQ(replay->Unused(), 0U) << "part of the capture was never replayed";
    EXPECT_GT(replay->Replayed(), 40U);
    ReplayChecks::ExpectSameContents(*original, *replayed);
    // The BridgeCo inventory replays too, so the published shape must match:
    // 10 PCM + 1 MIDI at 48 kHz, five rates, and the slot map.
    EXPECT_FALSE(replayed->extension.playback.formations.empty());
    const auto replayedGraph = Graph::BuildDiscoveryGraph(*replayed, "Phase 88");
    ReplayChecks::ExpectSameGraph(*rig.Unit()->GetDiscoveredGraph(), replayedGraph);
    EXPECT_EQ(replayedGraph.playback.channelCount, 10U);
    EXPECT_EQ(replayedGraph.playback.dataBlockSize, 11U);
    EXPECT_EQ(replayedGraph.playback.currentSampleRate, 48000U);
    EXPECT_EQ(replayedGraph.playback.supportedSampleRates.size(), 5U);
    EXPECT_TRUE(replayedGraph.captureAudioChannels.empty()); // no capture boundary in this exchange fixture
    for (const auto& feature : replayedGraph.controls) {
        if (feature.type != ASFW::Protocols::AVC::Descriptors::AudioFunctionBlockType::kFeature) continue;
        // Captured PHASE88 features are on monitor-mixer branches; none changes
        // recorded input gain or has a fixed one-to-one playback channel map.
        for (uint8_t channel = 0; channel <= feature.channelCount; ++channel)
            EXPECT_EQ(PlaceAvcControl(replayedGraph, feature, channel).scope, static_cast<uint32_t>('ptru'));
    }

}

TEST(AvcGoldenTests, Phase88DiscoveryDocumentPagesReassembleWithinTheWireLimit) {
    AvcGoldenRigOptions opts;
    opts.guid = kPhase88.guid;
    opts.nodeId = static_cast<uint16_t>(kPhase88.nodeId);
    opts.generation = kPhase88.generation;
    opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kBridgeCo);
    AvcGoldenRig rig(kPhase88, opts);
    rig.Sim().SetDescriptor(0x60, {0x80}, Fixtures::Phase88MusicStatus());
    rig.Sim().SetDescriptor(0x60, {0x00}, Fixtures::kPhase88MusicIdentifier);
    rig.Sim().SetDescriptor(0x08, {0x00}, Fixtures::kPhase88AudioIdentifier);
    rig.Sim().SetDescriptor(0x08, {0x10, 0x18, 0x00}, Fixtures::kPhase88TextRoot);
    rig.Sim().SetDescriptor(0x08, {0x10, 0x18, 0x01}, Fixtures::kPhase88TextChild);
    bool ok = false;
    rig.Unit()->Initialize([&](bool done) { ok = done; });
    rig.Settle();
    ASSERT_TRUE(ok);
    const auto snapshot = rig.Unit()->GetDiscoverySnapshot();
    const auto graph = rig.Unit()->GetDiscoveredGraph();
    const auto document = UserClient::Wire::BuildAVCDiscoveryDocument(snapshot.get(), graph.get(), rig.Unit()->CopyExchangeLog());

    // Well-formed: brackets balance outside strings, and the key facts are there.
    int depth = 0; bool inString = false, escaped = false;
    for (const char c : document) {
        if (inString) { if (escaped) escaped = false; else if (c == '\\') escaped = true; else if (c == '"') inString = false; continue; }
        if (c == '"') inString = true;
        else if (c == '{' || c == '[') ++depth;
        else if (c == '}' || c == ']') { --depth; ASSERT_GE(depth, 0); }
        ASSERT_TRUE(static_cast<unsigned char>(c) >= 0x20 && static_cast<unsigned char>(c) < 0x7F);
    }
    EXPECT_EQ(depth, 0);
    EXPECT_FALSE(inString);
    EXPECT_NE(document.find("\"format\":\"asfw.avc.discovery\""), std::string::npos);
    EXPECT_NE(document.find("\"complete\":true"), std::string::npos);
    EXPECT_NE(document.find("\"channels\":10"), std::string::npos);
    EXPECT_NE(document.find("\"elapsedUs\":"), std::string::npos);

    std::string reassembled;
    const auto checksum = UserClient::Wire::Fnv1a32(document);
    for (uint32_t offset = 0;;) {
        const auto page = UserClient::Wire::SerializeDiscoveryPage(document, static_cast<uint32_t>(snapshot->session.value),
                                                                   snapshot->route.generation.value, offset, 4096);
        ASSERT_LE(page.size(), 4096U);
        UserClient::Wire::AVCDiscoveryPageWire header{};
        std::memcpy(&header, page.data(), sizeof(header));
        EXPECT_EQ(header.magic, UserClient::Wire::kAVCDiscoveryDocumentMagic);
        EXPECT_EQ(header.totalBytes, document.size());
        EXPECT_EQ(header.checksum, checksum);
        EXPECT_EQ(header.offset, offset);
        if (header.length == 0) break;
        reassembled.append(reinterpret_cast<const char*>(page.data() + sizeof(header)), header.length);
        offset += header.length;
    }
    EXPECT_EQ(reassembled, document);
    EXPECT_GT(document.size(), 4096U) << "the Phase 88 document should need several pages";
    // The whole document, pinned: the Swift app's fixture is this file (ASFWTests/Fixtures).
    ::ASFW::Testing::ExpectTextMatchesGolden(document + "\n", "avc/phase88__discovery_document.json");
}


// ============================================================================
// User-client outputs pinned byte for byte (legacy removal bar)
// ============================================================================

namespace UserClientGolden {
/// The unit as the user client sees it through discovery.
class OneUnitDiscovery final : public IAVCDiscovery {
public:
    explicit OneUnitDiscovery(std::shared_ptr<AVCUnit> unit) : unit_(std::move(unit)) {}
    std::shared_ptr<AVCUnit> Unit(uint64_t) override { return unit_; }
    std::vector<std::shared_ptr<AVCUnit>> Units() override { return {unit_}; }
    void ReScanAllUnits() override {}
    std::shared_ptr<ASFW::AVC::IAvcUnit> LiveUnit(uint64_t) override { return nullptr; }
    std::shared_ptr<FCPTransport> AcquireFCPTransportForNodeID(uint16_t) override { return nullptr; }
private:
    std::shared_ptr<AVCUnit> unit_;
};

std::string Hex(const OSData* data) {
    if (!data) return "<none>\n";
    const auto* bytes = static_cast<const uint8_t*>(data->getBytesNoCopy());
    std::string out;
    for (size_t i = 0; i < data->getLength(); ++i) {
        char buf[4];
        std::snprintf(buf, sizeof(buf), "%02x", bytes[i]);
        out += buf;
        out += (i % 32 == 31) ? '\n' : ' ';
    }
    return out + "\n";
}

/// Every user-client output derived from discovery, as text.
std::string Capture(const std::shared_ptr<AVCUnit>& unit, uint64_t guid) {
    OneUnitDiscovery discovery(unit);
    UserClient::AVCHandler handler(&discovery);
    std::string out;
    const auto call = [&](const char* name, auto method, std::vector<uint64_t> scalars) {
        IOUserClientMethodArguments args{};
        args.scalarInput = scalars.data();
        args.scalarInputCount = static_cast<uint32_t>(scalars.size());
        const auto kr = (handler.*method)(&args);
        char header[96];
        std::snprintf(header, sizeof(header), "## %s kr=0x%08x\n", name, static_cast<unsigned>(kr));
        out += header;
        out += Hex(kr == kIOReturnSuccess ? args.structureOutput : nullptr);
        if (args.structureOutput) args.structureOutput->release();
    };
    call("GetAVCUnits", &UserClient::AVCHandler::GetAVCUnits, {});
    for (const auto& sub : unit->GetDiscoverySnapshot()->unit.subunits) {
        const auto type = static_cast<uint64_t>(sub.id.type);
        const std::vector<uint64_t> scalars{guid >> 32, guid & 0xFFFFFFFFu, type, sub.id.id};
        char name[64];
        std::snprintf(name, sizeof(name), "GetSubunitCapabilities type=%02llx id=%u",
                      static_cast<unsigned long long>(type), sub.id.id);
        call(name, &UserClient::AVCHandler::GetSubunitCapabilities, scalars);
        std::snprintf(name, sizeof(name), "GetSubunitDescriptor type=%02llx id=%u",
                      static_cast<unsigned long long>(type), sub.id.id);
        call(name, &UserClient::AVCHandler::GetSubunitDescriptor, scalars);
    }
    return out;
}
} // namespace UserClientGolden

TEST(AvcGoldenTests, CapturedDuetOutputBoundaryPublishesMasterWithoutModelOverride) {
    AvcGoldenRigOptions opts; opts.unitOptions=DiscoveryOptionsFor(AvcExtensionInventory::kNone);
    AvcGoldenRig rig(kDuet,opts);
    std::vector<uint8_t> music;
    for (size_t i=0;i<Fixtures::kDuetMusicStatusHex.size();i+=2)
        music.push_back(static_cast<uint8_t>(std::stoul(Fixtures::kDuetMusicStatusHex.substr(i,2),nullptr,16)));
    rig.Sim().SetDescriptor(0x60,{0x80},std::move(music));
    rig.Sim().SetDescriptor(0x08,{0x00},std::vector<uint8_t>(Fixtures::kDuetAudioIdentifierBytes.begin(),Fixtures::kDuetAudioIdentifierBytes.end()));
    // Exercise an incomplete PLUG_INFO inventory: Audio destination 0 must
    // still be queried from the identifier's declared feature input.
    rig.Sim().SetResponseOverride({0x01,0x08,0x02,0x00,0xff,0xff,0xff,0xff},
        {0x0c,0x08,0x02,0x00,0x00,0x01,0xff,0xff});
    // Exact captured STATUS replies in duet_descriptors.json, 2026-09-28.
    rig.Sim().SetResponseOverride({0x01,0xff,0x1a,0xff,0xff,0xfe,0x08,0x00},
        {0x0c,0xff,0x1a,0x70,0x60,0x01,0x08,0x00});
    rig.Sim().SetResponseOverride({0x01,0xff,0x1a,0xff,0xff,0xfe,0xff,0x00},
        {0x0c,0xff,0x1a,0x70,0x60,0x00,0xff,0x00});
    bool ok=false; rig.Unit()->Initialize([&](bool result){ok=result;});rig.Settle();ASSERT_TRUE(ok);
    const auto graph=rig.Unit()->GetDiscoveredGraph();ASSERT_TRUE(graph);
    ASSERT_EQ(graph->playbackAudioChannels.size(),2U);
    const auto feature=std::ranges::find_if(graph->controls,[](const auto& b){return b.type==ASFW::Protocols::AVC::Descriptors::AudioFunctionBlockType::kFeature;});
    ASSERT_NE(feature,graph->controls.end());EXPECT_TRUE(IsAvcOutputMaster(*graph,*feature));
}

TEST(AvcGoldenTests, DuetUserClientOutputsAreUnchanged) {
    AvcGoldenRigOptions opts;
    opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kNone);
    AvcGoldenRig rig(kDuet, opts);
    std::vector<uint8_t> music;
    for (size_t i = 0; i < Fixtures::kDuetMusicStatusHex.size(); i += 2)
        music.push_back(static_cast<uint8_t>(std::stoul(Fixtures::kDuetMusicStatusHex.substr(i, 2), nullptr, 16)));
    rig.Sim().SetDescriptor(0x60, {0x80}, std::move(music));
    rig.Sim().SetDescriptor(0x08, {0x00}, std::vector<uint8_t>(Fixtures::kDuetAudioIdentifierBytes.begin(),
                                                              Fixtures::kDuetAudioIdentifierBytes.end()));
    bool ok = false;
    rig.Unit()->Initialize([&](bool done) { ok = done; });
    rig.Settle();
    ASSERT_TRUE(ok);
    ::ASFW::Testing::ExpectTextMatchesGolden(UserClientGolden::Capture(rig.Unit(), kDuet.guid),
                                             "avc/duet__user_client.txt");
}


// ============================================================================
// Controls end to end (FW-206): user-client snapshot, a confirmed write, and
// the refusals, against the Phase 88 discovery graph.
// ============================================================================

namespace ControlsE2E {
std::shared_ptr<AVCUnit> AttachPhase88(AvcGoldenRig& rig, bool answerResolution) {
    // The captured Phase 88 does not answer the volume RESOLUTION query, so no
    // level is publishable from it (same rule as CoreAudio). To exercise a
    // level write, a test may let feature block 1 report a 1 dB resolution.
    if (answerResolution)
        rig.Sim().SetResponseOverride({0x01, 0x08, 0xB8, 0x81, 0x01, 0x01, 0x02, 0x00, 0x02},
                                      {0x0C, 0x08, 0xB8, 0x81, 0x01, 0x01, 0x02, 0x00, 0x02, 0x02, 0x01, 0x00});
    rig.Sim().SetDescriptor(0x60, {0x80}, Fixtures::Phase88MusicStatus());
    rig.Sim().SetDescriptor(0x60, {0x00}, Fixtures::kPhase88MusicIdentifier);
    rig.Sim().SetDescriptor(0x08, {0x00}, Fixtures::kPhase88AudioIdentifier);
    rig.Sim().SetDescriptor(0x08, {0x10, 0x18, 0x00}, Fixtures::kPhase88TextRoot);
    rig.Sim().SetDescriptor(0x08, {0x10, 0x18, 0x01}, Fixtures::kPhase88TextChild);
    rig.Sim().SetResponseOverride({0x01, 0xFF, 0x1A, 0xFF, 0xFF, 0xFE, 0xFF, 0x00},
                                  {0x0C, 0xFF, 0x1A, 0x10, 0x60, 0x00, 0xFF, 0x00});
    bool ok = false;
    rig.Unit()->Initialize([&](bool done) { ok = done; });
    rig.Settle();
    EXPECT_TRUE(ok);
    return rig.Unit();
}

kern_return_t Call(UserClient::ControlsHandler& handler, kern_return_t (UserClient::ControlsHandler::*method)(IOUserClientMethodArguments*),
                   std::vector<uint64_t> in, std::vector<uint64_t>& out, OSData** document = nullptr) {
    IOUserClientMethodArguments args{};
    args.scalarInput = in.data();
    args.scalarInputCount = static_cast<uint32_t>(in.size());
    out.assign(4, 0);
    args.scalarOutput = out.data();
    args.scalarOutputCount = static_cast<uint32_t>(out.size());
    const auto kr = (handler.*method)(&args);
    out.resize(args.scalarOutputCount);
    if (document) *document = kr == kIOReturnSuccess ? args.structureOutput : nullptr;
    else if (args.structureOutput) args.structureOutput->release();
    return kr;
}
} // namespace ControlsE2E

namespace {
struct LiveOnlyProtocol final : ASFW::Audio::IDeviceProtocol, ASFW::Audio::Controls::IControlProvider {
    size_t meters{1};
    bool ready{true};
    IOReturn Initialize() override { return kIOReturnSuccess; }
    IOReturn Shutdown() override { return kIOReturnSuccess; }
    const char* GetName() const override { return "live"; }
    ASFW::Audio::Controls::IControlProvider* Controls() noexcept override { return this; }
    std::optional<ASFW::Audio::Controls::ControlSnapshot> CopySnapshot() const override { return {}; }
    void SetParameter(ASFW::AudioModel::ParameterId, const ASFW::AudioModel::ParameterValue&, Completion) override {}
    IOReturn PollLive(ASFW::Audio::Controls::LiveControls& out) override {
        if (!ready) return kIOReturnNotReady;
        out.sample = 5;
        out.meters.assign(meters, {ASFW::AudioModel::MeterId{7}, -12.5});
        return kIOReturnSuccess;
    }
};
}

TEST(AvcGoldenTests, ControlsLiveIsOneUnpagedDocumentOrAClearError) {
    using namespace ControlsE2E;
    const auto protocol = std::make_shared<LiveOnlyProtocol>();
    UserClient::ControlsHandler handler(nullptr, [&](uint64_t guid) {
        return guid == 1 ? std::shared_ptr<ASFW::Audio::IDeviceProtocol>(protocol) : nullptr;
    });
    const auto live = &UserClient::ControlsHandler::GetControlLive;
    std::vector<uint64_t> out;
    OSData* data = nullptr;
    ASSERT_EQ(Call(handler, live, {0, 1}, out, &data), kIOReturnSuccess);
    ASSERT_NE(data, nullptr);
    EXPECT_EQ(std::string(static_cast<const char*>(data->getBytesNoCopy()), data->getLength()),
              "{\"schema\":\"asfw.controls.live.v1\",\"guid\":\"0x0000000000000001\",\"revision\":0,"
              "\"sequence\":0,\"sample\":5,\"lastRead\":0,\"parameters\":[],\"meters\":[[7,-12.5]]}");
    data->release();

    EXPECT_EQ(Call(handler, live, {0}, out), kIOReturnBadArgument);
    EXPECT_EQ(Call(handler, live, {0, 2}, out), kIOReturnUnsupported);
    protocol->ready = false;
    EXPECT_EQ(Call(handler, live, {0, 1}, out), kIOReturnNotReady);
    protocol->ready = true;
    protocol->meters = 1000; // more than one reply can carry
    EXPECT_EQ(Call(handler, live, {0, 1}, out), kIOReturnNoSpace);
}

namespace {
struct ControlChangeListener {
    std::vector<ASFW::Audio::Controls::ParameterChanged> events;
    ControlChangeListener() {
        EXPECT_TRUE(Protocols::AVC::FeatureChangeNotifications::Shared().Register(this,
            [](void* owner, const auto& feature) {
                static_cast<ControlChangeListener*>(owner)->events.push_back(
                    ASFW::Audio::Controls::ProjectAvcChange(feature));
            }));
    }
    ~ControlChangeListener() { Protocols::AVC::FeatureChangeNotifications::Shared().Unregister(this); }
};
}

TEST(AvcGoldenTests, ControlsWriteIsConfirmedByReadbackAndShowsInTheNextSnapshot) {
    using namespace ControlsE2E;
    namespace C = ASFW::Audio::Controls;
    namespace AM = ASFW::AudioModel;
    AvcGoldenRigOptions opts;
    opts.guid = kPhase88.guid;
    opts.nodeId = static_cast<uint16_t>(kPhase88.nodeId);
    opts.generation = kPhase88.generation;
    opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kBridgeCo);
    AvcGoldenRig rig(kPhase88, opts);
    const auto unit = AttachPhase88(rig, true);
    UserClientGolden::OneUnitDiscovery discovery(unit);
    UserClient::ControlsHandler handler(&discovery);
    const uint64_t guid = kPhase88.guid;
    std::vector<uint64_t> out;

    // The snapshot is served in the discovery-document page envelope.
    OSData* page = nullptr;
    ASSERT_EQ(Call(handler, &UserClient::ControlsHandler::GetControlSnapshot, {guid >> 32, guid & 0xFFFFFFFFu, 0}, out, &page), kIOReturnSuccess);
    ASSERT_NE(page, nullptr);
    ASSERT_GT(page->getLength(), sizeof(UserClient::Wire::AVCDiscoveryPageWire));
    UserClient::Wire::AVCDiscoveryPageWire header{};
    std::memcpy(&header, page->getBytesNoCopy(), sizeof(header));
    const std::string firstPage(static_cast<const char*>(page->getBytesNoCopy()) + sizeof(header), header.length);
    page->release();
    EXPECT_NE(firstPage.find("\"schema\":\"asfw.controls.v1\""), std::string::npos);

    // Pick a volume the projection published, and a legal target two steps below its maximum.
    const auto revision = unit->GetDiscoverySnapshot()->session.value;
    EXPECT_EQ(header.session, static_cast<uint32_t>(revision));
    const auto model = C::ProjectAvcControls(*unit->GetDiscoveredGraph(), revision);
    const auto volume = std::ranges::find_if(model.bindings, [](const auto& b) { return b.kind == C::AvcBindingKind::kFeatureVolume; });
    ASSERT_NE(volume, model.bindings.end());
    const double target = (volume->range.maximum - 2 * volume->range.resolution) / 256.0;
    const auto raw = static_cast<uint16_t>(static_cast<int16_t>(volume->range.maximum - 2 * volume->range.resolution));
    // Firmware may confirm a different legal step than the request.
    const double readback = target - volume->range.resolution / 256.0;
    const auto readbackRaw = static_cast<uint16_t>(static_cast<int16_t>(std::lround(readback * 256)));
    const uint8_t address = static_cast<uint8_t>(0x08 | volume->subunit);
    // The device acknowledges CONTROL and then reports the new CURRENT value on STATUS.
    const std::vector<uint8_t> operands{0xB8, 0x81, volume->block, 0x10, 0x02, volume->channel, 0x02};
    auto control = std::vector<uint8_t>{0x00, address}; control.insert(control.end(), operands.begin(), operands.end());
    auto status = std::vector<uint8_t>{0x01, address}; status.insert(status.end(), operands.begin(), operands.end());
    auto accepted = std::vector<uint8_t>{0x09, address}; accepted.insert(accepted.end(), operands.begin(), operands.end());
    accepted.insert(accepted.end(), {0x02, static_cast<uint8_t>(raw >> 8), static_cast<uint8_t>(raw)});
    auto stable = std::vector<uint8_t>{0x0C, address}; stable.insert(stable.end(), operands.begin(), operands.end());
    stable.insert(stable.end(), {0x02, static_cast<uint8_t>(readbackRaw >> 8), static_cast<uint8_t>(readbackRaw)});
    rig.Sim().SetResponseOverride(control, accepted);
    rig.Sim().SetResponseOverride(status, stable);

    const auto bits = std::bit_cast<uint64_t>(target);
    const auto id = volume->parameter.value;
    ControlChangeListener coreAudio, app;
    // Refusals happen before any bus traffic.
    EXPECT_EQ(Call(handler, &UserClient::ControlsHandler::SetControlParameter, {guid >> 32, guid & 0xFFFFFFFFu, revision + 1, id, 1, bits}, out), kIOReturnNotPermitted);
    EXPECT_EQ(Call(handler, &UserClient::ControlsHandler::SetControlParameter, {guid >> 32, guid & 0xFFFFFFFFu, revision, 0xFFFFFFu, 1, bits}, out), kIOReturnNotFound);
    EXPECT_EQ(Call(handler, &UserClient::ControlsHandler::SetControlParameter, {guid >> 32, guid & 0xFFFFFFFFu, revision, id, 0, 1}, out), kIOReturnBadArgument); // bool for a level
    EXPECT_EQ(Call(handler, &UserClient::ControlsHandler::SetControlParameter, {guid >> 32, guid & 0xFFFFFFFFu, revision, id, 1, std::bit_cast<uint64_t>(1000.0)}, out), kIOReturnBadArgument);

    EXPECT_TRUE(coreAudio.events.empty());
    EXPECT_TRUE(app.events.empty());
    ASSERT_EQ(Call(handler, &UserClient::ControlsHandler::SetControlParameter, {guid >> 32, guid & 0xFFFFFFFFu, revision, id, 1, bits}, out), kIOReturnSuccess);
    ASSERT_EQ(out.size(), 1U);
    const uint64_t request = out[0];
    rig.Settle();
    ASSERT_EQ(Call(handler, &UserClient::ControlsHandler::GetControlWriteResult, {request}, out), kIOReturnSuccess);
    ASSERT_EQ(out.size(), 2U);
    EXPECT_EQ(out[0], static_cast<uint64_t>(UserClient::ControlValueKind::kDouble));
    EXPECT_DOUBLE_EQ(std::bit_cast<double>(out[1]), readback);
    // A result is collected once.
    EXPECT_EQ(Call(handler, &UserClient::ControlsHandler::GetControlWriteResult, {request}, out), kIOReturnNotFound);

    ASSERT_EQ(coreAudio.events.size(), 1U);
    ASSERT_EQ(app.events.size(), 1U);
    const auto& event = app.events.front();
    EXPECT_EQ(event.sequence, coreAudio.events.front().sequence);
    EXPECT_EQ(event.guid, guid);
    EXPECT_EQ(event.revision, revision);
    EXPECT_EQ(event.parameterId, id);
    EXPECT_EQ(event.kind, 1U);
    EXPECT_DOUBLE_EQ(std::bit_cast<double>(event.bits), readback);
    EXPECT_EQ(unit->GetDiscoveredGraph()->featureChangeSequence, event.sequence);

    // The readback republished the graph, so the next projection carries the value.
    const auto after = C::ProjectAvcControls(*unit->GetDiscoveredGraph(), revision);
    const auto& value = after.state.parameters.at(volume->parameter);
    EXPECT_DOUBLE_EQ(std::get<double>(value.value), readback);
    EXPECT_EQ(value.origin, AM::StateOrigin::Observed);

    // An ACK without a successful STATUS readback must not emit anything.
    auto rejected = stable; rejected[0] = 0x0a;
    rig.Sim().ClearOverrides();
    rig.Sim().SetResponseOverride(control, accepted);
    rig.Sim().SetResponseOverride(status, rejected);
    ASSERT_EQ(Call(handler, &UserClient::ControlsHandler::SetControlParameter,
        {guid >> 32, guid & 0xFFFFFFFFu, revision, id, 1, bits}, out), kIOReturnSuccess);
    const auto failedRequest = out[0];
    rig.Settle();
    EXPECT_NE(Call(handler, &UserClient::ControlsHandler::GetControlWriteResult, {failedRequest}, out),
              kIOReturnSuccess);
    EXPECT_EQ(app.events.size(), 1U);
    EXPECT_EQ(coreAudio.events.size(), 1U);
}


TEST(AvcGoldenTests, ControlsMuteWriteOnCapturedPhase88IsConfirmed) {
    using namespace ControlsE2E;
    namespace C = ASFW::Audio::Controls;
    AvcGoldenRigOptions opts;
    opts.guid = kPhase88.guid;
    opts.nodeId = static_cast<uint16_t>(kPhase88.nodeId);
    opts.generation = kPhase88.generation;
    opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kBridgeCo);
    AvcGoldenRig rig(kPhase88, opts);
    const auto unit = AttachPhase88(rig, false);
    UserClientGolden::OneUnitDiscovery discovery(unit);
    UserClient::ControlsHandler handler(&discovery);
    const uint64_t guid = kPhase88.guid;
    const auto revision = unit->GetDiscoverySnapshot()->session.value;
    const auto model = C::ProjectAvcControls(*unit->GetDiscoveredGraph(), revision);
    const auto mute = std::ranges::find_if(model.bindings, [](const auto& b) { return b.kind == C::AvcBindingKind::kFeatureMute; });
    ASSERT_NE(mute, model.bindings.end());
    const uint8_t address = static_cast<uint8_t>(0x08 | mute->subunit);
    const std::vector<uint8_t> operands{0xB8, 0x81, mute->block, 0x10, 0x02, mute->channel, 0x01};
    auto control = std::vector<uint8_t>{0x00, address}; control.insert(control.end(), operands.begin(), operands.end());
    auto status = std::vector<uint8_t>{0x01, address}; status.insert(status.end(), operands.begin(), operands.end());
    auto accepted = std::vector<uint8_t>{0x09, address}; accepted.insert(accepted.end(), operands.begin(), operands.end());
    accepted.insert(accepted.end(), {0x01, 0x70}); // TRUE
    auto stable = std::vector<uint8_t>{0x0C, address}; stable.insert(stable.end(), operands.begin(), operands.end());
    stable.insert(stable.end(), {0x01, 0x70});
    rig.Sim().SetResponseOverride(control, accepted);
    rig.Sim().SetResponseOverride(status, stable);
    std::vector<uint64_t> out;
    ASSERT_EQ(Call(handler, &UserClient::ControlsHandler::SetControlParameter, {guid >> 32, guid & 0xFFFFFFFFu, revision, mute->parameter.value, 0, 1}, out), kIOReturnSuccess);
    const uint64_t request = out[0];
    rig.Settle();
    ASSERT_EQ(Call(handler, &UserClient::ControlsHandler::GetControlWriteResult, {request}, out), kIOReturnSuccess);
    EXPECT_EQ(out[0], static_cast<uint64_t>(UserClient::ControlValueKind::kBool));
    EXPECT_EQ(out[1], 1U);
    const auto after = C::ProjectAvcControls(*unit->GetDiscoveredGraph(), revision);
    EXPECT_TRUE(std::get<bool>(after.state.parameters.at(mute->parameter).value));
}

// What the driver ring shows for an attach: every discovered fact by its spec name, every unnamed value as
// UNKNOWN. The golden pins each name, so a renamed or dropped table entry fails here.
namespace {
[[nodiscard]] std::string JoinLines(const std::vector<std::string>& lines) {
    std::string text;
    for (const auto& line : lines) text += line + "\n";
    return text;
}
} // namespace

TEST(AvcGoldenTests, Phase88DiscoveryLogNamesEveryFact) {
    AvcGoldenRigOptions opts;
    opts.guid = kPhase88.guid;
    opts.nodeId = static_cast<uint16_t>(kPhase88.nodeId);
    opts.generation = kPhase88.generation;
    opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kBridgeCo);
    AvcGoldenRig rig(kPhase88, opts);
    rig.Sim().SetDescriptor(0x60, {0x80}, Fixtures::Phase88MusicStatus());
    rig.Sim().SetDescriptor(0x60, {0x00}, Fixtures::kPhase88MusicIdentifier);
    rig.Sim().SetDescriptor(0x08, {0x00}, Fixtures::kPhase88AudioIdentifier);
    rig.Sim().SetDescriptor(0x08, {0x10, 0x18, 0x00}, Fixtures::kPhase88TextRoot);
    rig.Sim().SetDescriptor(0x08, {0x10, 0x18, 0x01}, Fixtures::kPhase88TextChild);
    rig.Sim().SetResponseOverride({0x01, 0xFF, 0x1A, 0xFF, 0xFF, 0xFE, 0xFF, 0x00},
                                  {0x0C, 0xFF, 0x1A, 0x10, 0x60, 0x00, 0xFF, 0x00});
    bool ok = false;
    rig.Unit()->Initialize([&](bool done) { ok = done; });
    rig.Settle();
    ASSERT_TRUE(ok);
    const auto lines = ASFW::AVC::DiscoveryEngine::DescribeDiscovery(*rig.Unit()->GetDiscoverySnapshot(),
                                                                     rig.Unit()->GetDiscoveredGraph().get());
    for (const auto& line : lines) EXPECT_LE(line.size(), ASFW::AVC::DiscoveryEngine::kMaxDiscoveryLogLine) << line;
    ::ASFW::Testing::ExpectTextMatchesGolden(JoinLines(lines), "avc/phase88__discovery_log.txt");
}

TEST(AvcGoldenTests, DuetDiscoveryLogNamesEveryFact) {
    AvcGoldenRigOptions opts;
    opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kNone);
    AvcGoldenRig rig(kDuet, opts);
    std::vector<uint8_t> music;
    for (size_t i = 0; i < Fixtures::kDuetMusicStatusHex.size(); i += 2)
        music.push_back(static_cast<uint8_t>(std::stoul(Fixtures::kDuetMusicStatusHex.substr(i, 2), nullptr, 16)));
    rig.Sim().SetDescriptor(0x60, {0x80}, std::move(music));
    rig.Sim().SetDescriptor(0x08, {0x00}, std::vector<uint8_t>(Fixtures::kDuetAudioIdentifierBytes.begin(),
                                                              Fixtures::kDuetAudioIdentifierBytes.end()));
    bool ok = false;
    rig.Unit()->Initialize([&](bool done) { ok = done; });
    rig.Settle();
    ASSERT_TRUE(ok);
    const auto lines = ASFW::AVC::DiscoveryEngine::DescribeDiscovery(*rig.Unit()->GetDiscoverySnapshot(),
                                                                     rig.Unit()->GetDiscoveredGraph().get());
    for (const auto& line : lines) EXPECT_LE(line.size(), ASFW::AVC::DiscoveryEngine::kMaxDiscoveryLogLine) << line;
    ::ASFW::Testing::ExpectTextMatchesGolden(JoinLines(lines), "avc/duet__discovery_log.txt");
}

// The route's STATUS byte used to be dropped from the discovery document. It is there now, with the
// spec names beside the bytes, so a document reader sees `ready` and the departure from Table 7.7.
TEST(AvcGoldenTests, DuetDiscoveryDocumentCarriesTheDecodedRouteStatus) {
    AvcGoldenRigOptions opts;
    opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kNone);
    AvcGoldenRig rig(kDuet, opts);
    std::vector<uint8_t> music;
    for (size_t i = 0; i < Fixtures::kDuetMusicStatusHex.size(); i += 2)
        music.push_back(static_cast<uint8_t>(std::stoul(Fixtures::kDuetMusicStatusHex.substr(i, 2), nullptr, 16)));
    rig.Sim().SetDescriptor(0x60, {0x80}, std::move(music));
    rig.Sim().SetDescriptor(0x08, {0x00}, std::vector<uint8_t>(Fixtures::kDuetAudioIdentifierBytes.begin(),
                                                              Fixtures::kDuetAudioIdentifierBytes.end()));
    bool ok = false;
    rig.Unit()->Initialize([&](bool done) { ok = done; });
    rig.Settle();
    ASSERT_TRUE(ok);
    const auto snapshot = rig.Unit()->GetDiscoverySnapshot();
    const auto graph = rig.Unit()->GetDiscoveredGraph();
    const std::string document = UserClient::Wire::BuildAVCDiscoveryDocument(snapshot.get(), graph.get(), rig.Unit()->CopyExchangeLog());

    ASSERT_EQ(graph->probeResults.size(), snapshot->outcomes.size());
    bool rejected = false, unsupported = false, stable = false;
    for (const auto& probe : graph->probeResults) {
        EXPECT_FALSE(probe.command.empty());
        if (probe.responseCode == ResponseCode::kRejected) rejected = true;
        if (probe.responseCode == ResponseCode::kNotImplemented) unsupported = true;
        if (probe.responseCode == ResponseCode::kImplementedStable) {
            stable = true;
            EXPECT_FALSE(probe.responseOperands.empty());
        }
    }
    EXPECT_TRUE(rejected && unsupported && stable);
    EXPECT_NE(document.find("\"probeResults\":"), std::string::npos);
    EXPECT_NE(document.find("\"responseName\":\"NOT IMPLEMENTED(0x8)\""), std::string::npos);
    EXPECT_NE(document.find("\"firstOperand\":112"), std::string::npos);
    EXPECT_NE(document.find("\"status\":\"output_status=ready(0x3) conv=can change format(1) signal_status=identical(0x0)\""),
              std::string::npos);
    EXPECT_NE(document.find("\"sourceName\":\"iPCR[0] [ff 00]\""), std::string::npos);
    EXPECT_NE(document.find("\"deviations\":\"output_status beyond effective/not effective; conv set on a plug that is not an oPCR\""),
              std::string::npos);
}

TEST(AvcGoldenTests, Phase88UserClientOutputsAreUnchanged) {
    AvcGoldenRigOptions opts;
    opts.guid = kPhase88.guid;
    opts.nodeId = static_cast<uint16_t>(kPhase88.nodeId);
    opts.generation = kPhase88.generation;
    opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kBridgeCo);
    AvcGoldenRig rig(kPhase88, opts);
    rig.Sim().SetDescriptor(0x60, {0x80}, Fixtures::Phase88MusicStatus());
    rig.Sim().SetDescriptor(0x60, {0x00}, Fixtures::kPhase88MusicIdentifier);
    rig.Sim().SetDescriptor(0x08, {0x00}, Fixtures::kPhase88AudioIdentifier);
    rig.Sim().SetDescriptor(0x08, {0x10, 0x18, 0x00}, Fixtures::kPhase88TextRoot);
    rig.Sim().SetDescriptor(0x08, {0x10, 0x18, 0x01}, Fixtures::kPhase88TextChild);
    bool ok = false;
    rig.Unit()->Initialize([&](bool done) { ok = done; });
    rig.Settle();
    ASSERT_TRUE(ok);
    ::ASFW::Testing::ExpectTextMatchesGolden(UserClientGolden::Capture(rig.Unit(), kPhase88.guid),
                                             "avc/phase88__user_client.txt");
}

// ============================================================================
// 4. Onyx-i Attach Discovery
// ============================================================================

TEST(AvcGoldenTests, OnyxiCapturedFormationsDecodeWithTheCanonicalCodec) {
    // The documented Onyx-i capture holds only its unit ISO input plug 0
    // stream-format list (0xBF C1, four entries then REJECTED). It has no
    // PLUG INFO answer, so generic discovery cannot be replayed against it;
    // what it proves is the decode: four compound formats of 8 PCM, no MIDI.
    std::vector<uint32_t> rates;
    for (const auto& command : OnyxiData::kOnyxi.records) {
        if (command.responseCode != 0x0C) continue;
        const auto response = ParseResponse(command.response);
        ASSERT_TRUE(response.has_value()) << command.name;
        const auto reply = Cmd::StreamFormatCommand{
            .operands = {.form = Cmd::StreamFormatSubfunction::kList,
                         .opcode = Cmd::StreamFormatOpcode::kExtendedStreamFormat,
                         .plug = Cmd::PlugAddress::UnitPlug(Cmd::PlugDirection::kInput, Cmd::UnitPlugType::kPcr, 0),
                         .index = command.command[10]}}.Decode(response->operands);
        ASSERT_TRUE(reply.has_value()) << command.name;
        ASSERT_EQ(reply->format.kind, Cmd::StreamFormat::Kind::kCompoundAm824) << command.name;
        EXPECT_EQ(reply->format.compound.PcmChannels(), 8U);
        EXPECT_EQ(reply->format.compound.MidiChannels(), 0U);
        rates.push_back(*ToHz(reply->format.compound.rate));
    }
    EXPECT_EQ(rates, (std::vector<uint32_t>{44100, 48000, 96000, 88200}));
}

// ============================================================================
// 5. 1814 Allowlist Enforcement
// ============================================================================

TEST(AvcGoldenTests, Fw1814AllowlistEnforcement) {
    AvcGoldenRigOptions opts;
    opts.guid = 0x000D6C0400DA3D9AULL;
    opts.filter = Discovery::AvcCommandFilterId::MAudioSpecialBeBoB;
    AvcGoldenRig rig(kPhase88, opts);

    rig.Mark("## Allowed: InputSignalFormatProbe");
    Cmd::PlugSignalFormatCommand inCmd{
        .operands = {
            .direction = Cmd::PlugSignalDirection::kInput,
            .plugId = 0,
            .query = Cmd::SignalFormatQuery::kAm824Wildcard,
        }
    };
    auto inFrame = inCmd.Encode(CommandType::kStatus);
    ASSERT_TRUE(inFrame.has_value());
    bool inDone = false;
    rig.Transport().Submit(*inFrame, rig.Route().generation, [&](Reply reply) {
        inDone = true;
        EXPECT_EQ(KindOf(reply), std::nullopt);
    });
    rig.Settle();
    EXPECT_TRUE(inDone);

    rig.Mark("## Allowed: OutputSignalFormatProbe");
    Cmd::PlugSignalFormatCommand outCmd{
        .operands = {
            .direction = Cmd::PlugSignalDirection::kOutput,
            .plugId = 0,
            .query = Cmd::SignalFormatQuery::kAm824Wildcard,
        }
    };
    auto outFrame = outCmd.Encode(CommandType::kStatus);
    ASSERT_TRUE(outFrame.has_value());
    bool outDone = false;
    rig.Transport().Submit(*outFrame, rig.Route().generation, [&](Reply reply) {
        outDone = true;
        EXPECT_EQ(KindOf(reply), std::nullopt);
    });
    rig.Settle();
    EXPECT_TRUE(outDone);

    rig.Mark("## Allowed: RateControl48k");
    rig.Sim().SetResponseOverride(
        {0x00, 0xFF, 0x18, 0x00, 0x90, 0x02, 0xFF, 0xFF},
        {0x09, 0xFF, 0x18, 0x00, 0x90, 0x02, 0xFF, 0xFF});
    constexpr uint8_t ctrlBytes[] = {0x00, 0xFF, 0x18, 0x00, 0x90, 0x02, 0xFF, 0xFF};
    bool ctrlDone = false;
    rig.Transport().Submit(FrameOf(ctrlBytes), rig.Route().generation, [&](Reply reply) {
        ctrlDone = true;
        EXPECT_EQ(KindOf(reply), std::nullopt);
    });
    rig.Settle();
    EXPECT_TRUE(ctrlDone);

    // Refused commands (must never appear on wire)
    auto expectRefused = [&](const char* label, std::initializer_list<uint8_t> bytes) {
        rig.Mark(std::string("## Refused: ") + label);
        const std::vector<uint8_t> wire(bytes);
        bool refused = false;
        rig.Transport().Submit(FrameOf(wire), rig.Route().generation, [&](Reply reply) {
            refused = true;
            EXPECT_EQ(KindOf(reply), ASFW::AVC::AvcErrorKind::kRefused);
        });
        EXPECT_TRUE(refused);
    };

    expectRefused("UnitInfo", {0x01, 0xFF, 0x30, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF});
    expectRefused("SubunitInfo", {0x01, 0x08, 0x31, 0x07, 0xFF, 0xFF, 0xFF, 0xFF});
    expectRefused("PlugInfo", {0x01, 0xFF, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00});
    expectRefused("ExtendedStreamFormat", {0x01, 0xFF, 0x2F, 0xC1, 0x00, 0x00, 0x00, 0x00});

    rig.ExpectGolden("fw1814__allowlist_enforcement");
}

// ============================================================================
// 6. Generic Bus Reset Recovery
// ============================================================================

TEST(AvcGoldenTests, GenericBusResetRecovery) {
    AvcGoldenRigOptions opts;
    opts.guid = 0x0003DB0A0000D112ULL;
    opts.nodeId = 0;
    opts.generation = 1;
    opts.allowBusResetRetry = true;

    AvcGoldenRig rig(kDuet, opts);

    Protocols::AVC::FCPTransportConfig config{};
    config.allowBusResetRetry = true;
    config.maxRetries = 1;
    config.timeoutMs = 100;
    config.interimTimeoutMs = 500;

    auto transport = std::make_shared<Protocols::AVC::FCPTransport>();
    ASSERT_TRUE(transport->init(&rig.Bus(), &rig.Bus(), rig.Unit()->GetDevice().get(),
                                rig.Routes(), rig.Timers(), config));
    rig.SetActiveTransport(transport);

    rig.Mark("## Submit Idempotent Command Gen 1");

    bool resetTriggered = false;
    rig.Bus().SetWriteResponder([&](Async::FWAddress addr, std::span<const uint8_t> data) {
        if (!resetTriggered && addr.addressHi == 0xFFFF && addr.addressLo == 0xF0000B00) {
            resetTriggered = true;
            rig.Bus().BusReset();
            rig.Transport().OnBusReset(2);

            Discovery::ConfigROM romGen2{};
            romGen2.bib.guid = opts.guid;
            romGen2.gen = FW::Generation{2};
            romGen2.nodeId = opts.nodeId;
            (void)rig.Routes().UpsertFromROM(romGen2, Discovery::LinkPolicy{});
            const auto newRoute = rig.Routes().CurrentRoute(opts.guid);
            ASSERT_TRUE(newRoute.has_value());
            rig.Transport().OnRouteRevalidated(*newRoute);
            return;
        }

        if (addr.addressHi == 0xFFFF && addr.addressLo == 0xF0000B00) {
            auto respOpt = rig.Sim().FindResponse(data);
            if (respOpt) {
                rig.Transport().OnFCPResponse(opts.nodeId, 2, *respOpt);
            }
        }
    });

    // A STATUS: idempotent, so the reset may replay it on the rebound route.
    constexpr uint8_t queryBytes[] = {0x01, 0xFF, 0x18, 0x00, 0xFF, 0xFF, 0xFF, 0xFF};
    bool done = false;
    rig.Transport().Submit(FrameOf(queryBytes), rig.Route().generation, [&](Reply reply) {
        done = true;
        EXPECT_EQ(KindOf(reply), std::nullopt);
    });

    rig.Settle();

    EXPECT_TRUE(done);
    rig.ExpectGolden("generic__bus_reset_recovery");
}

// ============================================================================
// 7. Generic Interim and Timeout
// ============================================================================

TEST(AvcGoldenTests, GenericInterimAndTimeout) {
    AvcGoldenRigOptions opts;
    opts.guid = 0x0003DB0A0000D112ULL;
    opts.nodeId = 0;
    opts.generation = 1;
    opts.timeoutMs = 50;
    opts.interimTimeoutMs = 150;

    AvcGoldenRig rig(kDuet, opts);

    Protocols::AVC::FCPTransportConfig config{};
    config.timeoutMs = 50;
    config.interimTimeoutMs = 150;
    config.maxRetries = 0;

    auto transport = std::make_shared<Protocols::AVC::FCPTransport>();
    ASSERT_TRUE(transport->init(&rig.Bus(), &rig.Bus(), rig.Unit()->GetDevice().get(),
                                rig.Routes(), rig.Timers(), config));
    rig.SetActiveTransport(transport);

    // Part 1: Interim response followed by final response
    rig.Mark("## InterimResponse");
    rig.Sim().SetInterimNext(true);

    constexpr uint8_t queryBytes[] = {0x01, 0xFF, 0x18, 0x00, 0xFF, 0xFF, 0xFF, 0xFF};
    const auto cmd = FrameOf(queryBytes);

    bool interimDone = false;
    rig.Transport().Submit(cmd, rig.Route().generation, [&](Reply reply) {
        interimDone = true;
        EXPECT_EQ(KindOf(reply), std::nullopt);
    });
    rig.Settle();
    EXPECT_TRUE(interimDone);

    // Part 2: Timeout response
    rig.Mark("## TimeoutResponse");
    rig.Sim().SetTimeoutNext(true);

    bool timeoutDone = false;
    rig.Transport().Submit(cmd, rig.Route().generation, [&](Reply reply) {
        timeoutDone = true;
        EXPECT_EQ(KindOf(reply), ASFW::AVC::AvcErrorKind::kTimeout);
    });
    rig.Timers().Advance(51ULL * 1'000'000ULL);
    rig.Settle();
    EXPECT_TRUE(timeoutDone);

    rig.ExpectGolden("generic__interim_and_timeout");
}

// ============================================================================
// Extension inventory runs inside the discovery status
// ============================================================================

TEST(AvcGoldenTests, ExtensionInventoryHoldsDiscoveryOpenUntilItFinishes) {
    std::function<void()> finish;
    AvcGoldenRigOptions opts;
    opts.unitOptions.extensionInventory = [&finish](ASFW::AVC::IAvcUnit&, ASFW::AVC::DiscoveryEngine::SnapshotLease,
                                                    std::function<void(ASFW::AVC::DiscoveryEngine::ExtensionFacts)> done) {
        finish = [done = std::move(done)] { done({}); };
    };
    AvcGoldenRig rig(kDuet, opts);

    bool completed = false;
    rig.Unit()->Initialize([&](bool) { completed = true; });
    rig.Settle();
    // A refresh polls this status: it must not read Completed while the
    // vendor inventory is still on the wire.
    ASSERT_TRUE(finish);
    EXPECT_FALSE(completed);
    EXPECT_EQ(rig.Unit()->GetDiscoveryStatus(), Protocols::AVC::AVCDiscoveryStatus::Running);

    finish();
    rig.Settle();
    EXPECT_TRUE(completed);
    EXPECT_EQ(rig.Unit()->GetDiscoveryStatus(), Protocols::AVC::AVCDiscoveryStatus::Completed);
}

// A successful clock operation must update the published graph, not merely the family's
// appliedClock_. The device readback is supplied only after the settle delay.
TEST(AvcGoldenTests, DuetConfirmedRateUpdatesGraphAndDocumentButFailedReadbackDoesNot) {
    for (const bool confirm : {false, true}) {
        SCOPED_TRACE(confirm);
        AvcGoldenRigOptions opts;
        opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kNone);
        AvcGoldenRig rig(kDuet, opts);
        bool discovered = false;
        rig.Unit()->Initialize([&](bool ok) { discovered = ok; });
        rig.Settle();
        ASSERT_TRUE(discovered);
        const auto before = rig.Unit()->GetDiscoveredGraph();
        ASSERT_NE(before, nullptr);
        const auto originalRate = before->playback.currentSampleRate;
        const auto snapshot = rig.Unit()->GetDiscoverySnapshot();
        const auto query = [&](uint8_t opcode, uint8_t sfc) {
            rig.Sim().SetResponseOverride({0x01, 0xff, opcode, 0x00, 0xff, 0xff, 0xff, 0xff},
                                          {0x0c, 0xff, opcode, 0x00, 0x90, sfc, 0xff, 0xff});
        };
        query(0x19, 0x01); query(0x18, 0x01);
        for (uint8_t opcode : {uint8_t{0x19}, uint8_t{0x18}}) {
            rig.Sim().SetResponseOverride({0x00, 0xff, opcode, 0x00, 0x90, 0x02, 0xff, 0xff},
                                          {0x09, 0xff, opcode, 0x00, 0x90, 0x02, 0xff, 0xff});
            rig.Sim().SetResponseOverride({0x00, 0xff, opcode, 0x00, 0x90, 0x01, 0xff, 0xff},
                                          {0x09, 0xff, opcode, 0x00, 0x90, 0x01, 0xff, 0xff});
        }
        Audio::Oxford::Apogee::ApogeeDuetProtocol protocol(
            rig.Bus(), rig.Bus(), rig.Route(), &rig.Routes(), nullptr, nullptr, 100U, &rig.Timers());
        protocol.UpdateRuntimeContext(rig.Route(), rig.Unit());
        bool completed = false;
        protocol.ApplyClockConfig(Audio::AudioClockConfig{.sampleRateHz = 48000},
            [&](IOReturn status, const Audio::DuplexClockApplyResult&) {
                completed = true;
                EXPECT_EQ(status == kIOReturnSuccess, confirm);
                EXPECT_EQ(rig.Unit()->GetDiscoveredGraph()->playback.currentSampleRate,
                          confirm ? 48000U : originalRate);
            });
        rig.Settle();
        EXPECT_FALSE(completed);
        EXPECT_EQ(rig.Unit()->GetDiscoveredGraph(), before);
        rig.Sim().ClearOverrides();
        query(0x19, 0x02); query(0x18, confirm ? 0x02 : 0x01);
        rig.Timers().Advance(101ULL * 1'000'000ULL);
        rig.Settle();
        EXPECT_TRUE(completed);
        const auto after = rig.Unit()->GetDiscoveredGraph();
        EXPECT_EQ(before->playback.currentSampleRate, originalRate); // old lease stays immutable
        EXPECT_EQ(after->capture.currentSampleRate, confirm ? 48000U : before->capture.currentSampleRate);
        EXPECT_EQ(rig.Unit()->GetDiscoverySnapshot(), snapshot); // captured probes remain intact
        if (confirm) {
            const auto document = UserClient::Wire::BuildAVCDiscoveryDocument(snapshot.get(), after.get(), {});
            EXPECT_NE(document.find("\"rate\":48000"), std::string::npos);
            auto staleRoute = rig.Route();
            ++staleRoute.routeEpoch;
            rig.Unit()->RememberConfirmedDuplexRate(staleRoute, 96000);
            rig.Unit()->RememberConfirmedDuplexRate(rig.Route(), 0);
            EXPECT_EQ(rig.Unit()->GetDiscoveredGraph(), after);
            rig.Sim().ClearOverrides();
            rig.Sim().SetResponseOverride({0x01, 0xff, 0x31}, {0x08, 0xff, 0x31, 0x07, 0xff, 0xff, 0xff, 0xff});
            bool rescanCompleted = false;
            rig.Unit()->Initialize([&](bool ok) { rescanCompleted = true; EXPECT_FALSE(ok); });
            rig.Settle();
            rig.Timers().Advance(2'000'000'000ULL);
            rig.Settle();
            EXPECT_TRUE(rescanCompleted);
            EXPECT_EQ(rig.Unit()->GetDiscoveredGraph(), after);
        }
    }
}

TEST(AvcGoldenTests, VolumeLimitsAreReadPerConfirmedChannelAndRetainedInTheGraph) {
    AvcGoldenRigOptions opts; opts.unitOptions = DiscoveryOptionsFor(AvcExtensionInventory::kNone);
    AvcGoldenRig rig(kDuet, opts);
    rig.Sim().SetDescriptor(0x08, {0x00}, std::vector<uint8_t>(Fixtures::kDuetAudioIdentifierBytes.begin(),
                                                          Fixtures::kDuetAudioIdentifierBytes.end()));
    // Synthetic per-channel limits exercise the discovery logic. These are not
    // new hardware observations or assumptions about the Duet master channel.
    for (uint8_t channel = 0; channel <= 2; ++channel) {
        for (uint8_t attribute : {uint8_t{0x10}, uint8_t{2}, uint8_t{3}, uint8_t{1}}) {
            std::vector<uint8_t> command{1, 8, 0xb8, 0x81, 1, attribute, 2, channel, 2, 2, 0xff, 0xff};
            auto response = command; response[0] = 0x0c;
            response[10] = attribute == 2 ? 0xc0 : attribute == 1 ? 1 : 0;
            response[11] = 0;
            rig.Sim().SetResponseOverride(command, response);
        }
    }
    bool initialized{};
    rig.Unit()->Initialize([&](bool ok) { initialized = ok; }); rig.Settle(); ASSERT_TRUE(initialized);
    const auto graph = rig.Unit()->GetDiscoveredGraph(); ASSERT_TRUE(graph); ASSERT_EQ(graph->featureChannels.size(), 3);
    for (const auto& channel : graph->featureChannels) {
        EXPECT_EQ(channel.volume, 0); EXPECT_EQ(channel.minimum, -16384); EXPECT_EQ(channel.maximum, 0); EXPECT_EQ(channel.resolution, 256);
    }
    const auto snapshot = rig.Unit()->GetDiscoverySnapshot(); ASSERT_TRUE(snapshot);
    EXPECT_EQ(std::ranges::count_if(snapshot->features, [](const auto& status) {
        return status.control == Cmd::FeatureControl::kVolume && status.attribute != Cmd::ControlAttribute::kCurrent;
    }), 9);
    auto changed = Cmd::FeatureReply{.functionBlockId = 1, .channel = 0, .control = Cmd::FeatureControl::kVolume,
                                    .data = {0xff, 0x00}, .dataLength = 2};
    ControlChangeListener coreAudio, app;
    rig.Unit()->RememberConfirmedFeature(rig.Route(), 0, changed);
    ASSERT_EQ(coreAudio.events.size(), 1U);
    ASSERT_EQ(app.events.size(), 1U);
    EXPECT_EQ(coreAudio.events.front().sequence, app.events.front().sequence);
    EXPECT_DOUBLE_EQ(std::bit_cast<double>(app.events.front().bits), -1.0);
    // A repeated confirmed value is not another change.
    rig.Unit()->RememberConfirmedFeature(rig.Route(), 0, changed);
    EXPECT_EQ(app.events.size(), 1U);
    EXPECT_TRUE(rig.Unit()->HasUserFeaturePreference(0, 1));
    EXPECT_EQ(rig.Unit()->GetDiscoveredGraph()->featureChannels.front().volume, -256);
    EXPECT_EQ(graph->featureChannels.front().volume, 0); // previous immutable lease remains valid
    auto stale = rig.Route(); ++stale.routeEpoch;
    changed.data = {0xfe, 0x00};
    rig.Unit()->RememberConfirmedFeature(stale, 0, changed);
    EXPECT_EQ(app.events.size(), 1U);
    EXPECT_EQ(rig.Unit()->GetDiscoveredGraph()->featureChannels.front().volume, -256);
    const auto document = UserClient::Wire::BuildAVCDiscoveryDocument(snapshot.get(), rig.Unit()->GetDiscoveredGraph().get(), {});
    EXPECT_NE(document.find("\"featureChannels\""), std::string::npos);
    EXPECT_NE(document.find("\"minimum\":-16384"), std::string::npos);
}


// The app snaps a slider onto min + k * step and SetControlParameter checks the
// same grid, so the document must carry the exact step. AV/C volumes step in
// 1/256 dB, which a fixed four-decimal print rounded to 0.0039.
TEST(AvcGoldenTests, ControlSnapshotCarriesTheExactAvcVolumeStep) {
    namespace AM = ASFW::AudioModel;
    AM::Topology topology;
    topology.revision = 3;
    topology.nodes.push_back(AM::Node{.id = AM::NodeId{1}, .name = "Feature 1", .body = AM::ProcessorNode{}});
    topology.parameters.push_back(AM::Parameter{
        .id = AM::ParameterId{2}, .target = AM::ParameterTarget{AM::NodeId{1}}, .semantic = AM::ParameterSemantic::Level,
        .domain = AM::ScalarDomain{.min = -128.0, .max = 0.0, .step = 1.0 / 256.0, .unit = AM::ScalarUnit::Decibels},
        .name = "Master Volume"});
    AM::DeviceState state;
    state.topologyRevision = 3;
    state.parameters.emplace(AM::ParameterId{2}, AM::ParameterState{.value = -12.0 - 1.0 / 256.0,
                                                                    .origin = AM::StateOrigin::Observed});
    const auto json = UserClient::Wire::BuildControlSnapshotDocument(1, "avc", topology, state);
    EXPECT_NE(json.find("\"step\":0.00390625"), std::string::npos) << json;
    EXPECT_NE(json.find("\"min\":-128,"), std::string::npos) << json;
    EXPECT_NE(json.find("\"value\":-12.00390625"), std::string::npos) << json;
}

TEST(AvcGoldenTests, ControlChangeUnregisterWithdrawsOnlyItsListener) {
    Protocols::AVC::FeatureChangeNotifications notifications;
    std::vector<Protocols::AVC::FeatureChange> a, b;
    const auto collect = [](void* context, const Protocols::AVC::FeatureChange& event) {
        static_cast<std::vector<Protocols::AVC::FeatureChange>*>(context)->push_back(event);
    };
    ASSERT_TRUE(notifications.Register(&a, collect));
    ASSERT_TRUE(notifications.Register(&b, collect));
    notifications.Publish({.revision = 1, .value = -256});
    notifications.Unregister(&a);
    notifications.Publish({.revision = 1, .mute = true, .value = 1});
    EXPECT_EQ(a.size(), 1U);
    ASSERT_EQ(b.size(), 2U);
    EXPECT_LT(b[0].sequence, b[1].sequence);
    notifications.Unregister(&b);
}

TEST(AvcGoldenTests, ControlChangeUnregisterDrainsACallbackInFlight) {
    Protocols::AVC::FeatureChangeNotifications notifications;
    struct Consumer { std::latch entered{1}, release{1}; unsigned calls{0}; } consumer;
    ASSERT_TRUE(notifications.Register(&consumer, [](void* owner, const auto&) {
        auto& state = *static_cast<Consumer*>(owner);
        ++state.calls;
        state.entered.count_down();
        state.release.wait();
    }));
    std::thread publisher([&] { notifications.Publish({.value = 1}); });
    consumer.entered.wait();
    std::latch unregisterStarted{1};
    std::atomic<bool> unregistered{false};
    std::thread teardown([&] {
        unregisterStarted.count_down();
        notifications.Unregister(&consumer);
        unregistered.store(true);
    });
    unregisterStarted.wait();
    EXPECT_FALSE(unregistered.load());
    consumer.release.count_down();
    publisher.join(); teardown.join();
    EXPECT_TRUE(unregistered.load());
    notifications.Publish({.value = 2});
    EXPECT_EQ(consumer.calls, 1U);
}
