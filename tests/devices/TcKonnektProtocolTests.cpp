// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2027 ASFireWire Project
//
// TcKonnektProtocol's live path: one bus read at a time, only while polled,
// values of the last finished read, events only for changed fields.

#include <gtest/gtest.h>

#include "Testing/HostDriverKitStubs.hpp"
#include "Async/Interfaces/IFireWireBus.hpp"
#include "Audio/Controls/ControlNotifications.hpp"
#include "Audio/Protocols/DICE/Core/DICETypes.hpp"
#include "Audio/Protocols/DICE/TCElectronic/TcKonnektDesktop6.hpp"
#include "Audio/Protocols/DICE/TCElectronic/TcKonnektProtocol.hpp"
#include "Discovery/DeviceRegistry.hpp"
#include "UserClient/WireFormats/ControlSnapshotDocument.hpp"
#include "FakeDiceWaitClock.hpp"
#include "FakeTimerScheduler.hpp"

#include <algorithm>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace ASFW::Audio::DICE::TCElectronic;
namespace AM = ASFW::AudioModel;
namespace C = ASFW::Audio::Controls;
namespace K6 = ASFW::Audio::DICE::TCElectronic::Desktop6;
namespace Wire = ASFW::UserClient::Wire;
using ASFW::Async::AsyncHandle;
using ASFW::Async::AsyncStatus;

namespace {

constexpr uint64_t kGuid = (0x000166ULL << 40) | (0x24ULL << 22) | 1ULL;

/// The unit's segment space. Every answer waits for Step(), as on a real bus.
class KonnektBus final : public ASFW::Async::IFireWireBus {
public:
    AsyncHandle ReadBlock(ASFW::FW::Generation, ASFW::FW::NodeId, ASFW::Async::FWAddress address, uint32_t length,
                          ASFW::FW::FwSpeed, ASFW::Async::InterfaceCompletionCallback callback) override {
        ++reads;
        pending_.push_back([this, address, length, callback = std::move(callback)] {
            if (fail) { callback(AsyncStatus::kTimeout, {}); return; }
            std::vector<uint8_t> payload(memory.begin() + Index(address), memory.begin() + Index(address) + length);
            callback(AsyncStatus::kSuccess, payload);
        });
        return AsyncHandle{++handle_};
    }
    AsyncHandle WriteBlock(ASFW::FW::Generation, ASFW::FW::NodeId, ASFW::Async::FWAddress address,
                           std::span<const uint8_t> data, ASFW::FW::FwSpeed,
                           ASFW::Async::InterfaceCompletionCallback callback) override {
        pending_.push_back([this, address, bytes = std::vector<uint8_t>(data.begin(), data.end()),
                            callback = std::move(callback)] {
            std::ranges::copy(bytes, memory.begin() + Index(address));
            callback(AsyncStatus::kSuccess, {});
        });
        return AsyncHandle{++handle_};
    }
    AsyncHandle Lock(ASFW::FW::Generation, ASFW::FW::NodeId, ASFW::Async::FWAddress, ASFW::FW::LockOp,
                     std::span<const uint8_t>, uint32_t, ASFW::FW::FwSpeed,
                     ASFW::Async::InterfaceCompletionCallback callback) override {
        callback(AsyncStatus::kTimeout, {});
        return AsyncHandle{++handle_};
    }
    bool Cancel(AsyncHandle) override { return false; }
    ASFW::FW::FwSpeed GetSpeed(ASFW::FW::NodeId) const override { return ASFW::FW::FwSpeed::S400; }
    uint32_t HopCount(ASFW::FW::NodeId, ASFW::FW::NodeId) const override { return 1; }
    ASFW::FW::Generation GetGeneration() const override { return ASFW::FW::Generation{1}; }
    ASFW::FW::NodeId GetLocalNodeID() const override { return ASFW::FW::NodeId{0}; }

    void Settle() {
        while (!pending_.empty()) {
            auto next = std::move(pending_.front());
            pending_.pop_front();
            next();
        }
    }
    void Put(uint8_t segment, uint32_t offset, int32_t value) {
        StoreBE32(memory, K6::kSegments[segment].offset + offset, static_cast<uint32_t>(value));
    }

    std::vector<uint8_t> memory = std::vector<uint8_t>(0x3000, 0);
    int reads{0};
    bool fail{false};

private:
    static ptrdiff_t Index(ASFW::Async::FWAddress address) {
        const auto base = static_cast<uint32_t>(ASFW::Audio::DICE::DICEAbsoluteAddress(kKonnektBaseOffset));
        return static_cast<ptrdiff_t>(address.addressLo - base);
    }
    std::deque<std::function<void()>> pending_;
    uint32_t handle_{0};
};

struct Rig {
    ASFW::Discovery::DeviceRegistry registry;
    KonnektBus bus;
    ASFW::Testing::FakeTimerScheduler timer;
    ASFW::Testing::FakeDiceWaitClock clock{timer};
    std::shared_ptr<TcKonnektProtocol> protocol;
    std::vector<C::ParameterChanged> events;

    Rig() {
        ASFW::Discovery::ConfigROM rom{};
        rom.bib.guid = kGuid;
        rom.gen = ASFW::FW::Generation{1};
        rom.nodeId = 2;
        (void)registry.UpsertFromROM(rom, ASFW::Discovery::LinkPolicy{});
        protocol = std::make_shared<TcKonnektProtocol>(K6::kModel, bus, bus, registry, *registry.CurrentRoute(kGuid),
                                                       nullptr, clock, nullptr);
        bus.Put(K6::Meter, 0, -500);
        EXPECT_TRUE(C::ControlNotifications::Shared().Register(this, [](void* owner, const C::ParameterChanged& e) {
            static_cast<Rig*>(owner)->events.push_back(e);
        }));
    }
    ~Rig() { C::ControlNotifications::Shared().Unregister(this); }

    void Prepare() {
        IOReturn status = kIOReturnError;
        protocol->Prepare([&](IOReturn s) { status = s; });
        bus.Settle();
        ASSERT_EQ(status, kIOReturnSuccess);
        bus.reads = 0;
    }
    C::LiveControls Poll() {
        C::LiveControls live;
        EXPECT_EQ(protocol->PollLive(live), kIOReturnSuccess);
        return live;
    }
};

AM::ParameterId Id(const char* name) {
    for (size_t i = 0; i < K6::kModel.fields.size(); ++i) {
        if (std::strcmp(K6::kModel.fields[i].name, name) == 0) return ParameterIdFor(i);
    }
    ADD_FAILURE() << "no field " << name;
    return {};
}

AM::ParameterValue Value(const C::LiveControls& live, const char* name) {
    const auto id = Id(name);
    for (const auto& [key, value] : live.parameters) if (key == id) return value;
    ADD_FAILURE() << name << " is not live";
    return false;
}

} // namespace

TEST(TcKonnektProtocol, PollIsNotReadyAndSilentBeforePrepare) {
    Rig rig;
    C::LiveControls live;
    EXPECT_EQ(rig.protocol->PollLive(live), kIOReturnNotReady);
    EXPECT_EQ(rig.bus.reads, 0);
}

TEST(TcKonnektProtocol, PollReadsThreeSegmentsOnceAndReportsThemOnTheNextPoll) {
    Rig rig;
    rig.Prepare();
    EXPECT_EQ(rig.bus.reads, 0); // nobody polls: no traffic

    rig.bus.Put(K6::Meter, 0, -94);
    auto live = rig.Poll();
    EXPECT_EQ(live.sample, 0U);
    EXPECT_DOUBLE_EQ(live.meters.at(0).second, -50.0); // as of Prepare
    live = rig.Poll(); // the first read is still out: no second one
    EXPECT_EQ(rig.bus.reads, 1);
    rig.bus.Settle();
    EXPECT_EQ(rig.bus.reads, 3);

    live = rig.Poll();
    EXPECT_EQ(live.sample, 1U);
    EXPECT_NEAR(live.meters.at(0).second, -9.4, 1e-9);
    EXPECT_NEAR(rig.protocol->CopySnapshot()->state.meters.at(AM::MeterId{kKonnektMeterBase}), -9.4, 1e-9);
    EXPECT_TRUE(rig.events.empty()); // a level alone publishes nothing
}

TEST(TcKonnektProtocol, ASurfaceChangeReachesTheSnapshotAndPublishesOneEvent) {
    Rig rig;
    rig.Prepare();
    rig.bus.Put(K6::Panel, 20, 1);
    (void)rig.Poll();
    rig.bus.Settle();

    const auto live = rig.Poll();
    EXPECT_TRUE(std::get<bool>(Value(live, "Reverb Active")));
    ASSERT_EQ(rig.events.size(), 1U);
    EXPECT_EQ(rig.events[0].parameterId, Id("Reverb Active").value);
    EXPECT_EQ(live.sequence, rig.events[0].sequence);
    const auto snapshot = rig.protocol->CopySnapshot();
    EXPECT_TRUE(std::get<bool>(snapshot->state.parameters.at(Id("Reverb Active")).value));
}

TEST(TcKonnektProtocol, AFailedReadKeepsTheValuesAndTheNextOneRecovers) {
    Rig rig;
    rig.Prepare();
    rig.bus.Put(K6::Panel, 20, 1);
    rig.bus.fail = true;
    (void)rig.Poll();
    rig.bus.Settle();
    rig.bus.fail = false;

    auto live = rig.Poll();
    EXPECT_NE(live.lastRead, kIOReturnSuccess);
    EXPECT_EQ(live.sample, 0U);
    EXPECT_FALSE(std::get<bool>(Value(live, "Reverb Active")));
    rig.bus.Settle();
    live = rig.Poll();
    EXPECT_EQ(live.lastRead, kIOReturnSuccess);
    EXPECT_TRUE(std::get<bool>(Value(live, "Reverb Active")));
}

TEST(TcKonnektProtocol, AWriteDuringALiveReadWaitsForItAndIsConfirmed) {
    Rig rig;
    rig.Prepare();
    (void)rig.Poll();
    IOReturn status = kIOReturnError;
    AM::ParameterValue confirmed = false;
    rig.protocol->SetParameter(Id("Speaker Dim"), true, [&](IOReturn s, AM::ParameterValue v) {
        status = s;
        confirmed = v;
    });
    rig.bus.Settle();
    EXPECT_EQ(status, kIOReturnSuccess);
    EXPECT_TRUE(std::get<bool>(confirmed));
    EXPECT_TRUE(std::get<bool>(Value(rig.Poll(), "Speaker Dim")));
}

TEST(TcKonnektProtocol, FinishedReadsDoNotKeepTheProtocolAlive) {
    Rig rig;
    rig.Prepare();
    (void)rig.Poll();
    rig.bus.Settle();
    const std::weak_ptr<TcKonnektProtocol> weak = rig.protocol;
    rig.protocol.reset();
    EXPECT_TRUE(weak.expired());
}

TEST(TcKonnektProtocol, TheSnapshotDocumentNamesMetersAndTheLiveDocumentFitsOneReply) {
    Rig rig;
    rig.Prepare();
    const auto before = rig.protocol->CopySnapshot();
    const auto document = [](const C::ControlSnapshot& s) {
        return Wire::BuildControlSnapshotDocument(kGuid, s.family, s.topology, s.state, s.sequence);
    };
    const auto text = document(*before);
    EXPECT_NE(text.find("\"meters\":[{\"id\":1414332416,\"name\":\"Analog In 1\",\"semantic\":\"level\""),
              std::string::npos);

    rig.bus.Put(K6::Meter, 0, -94);
    (void)rig.Poll();
    rig.bus.Settle();
    EXPECT_EQ(document(*rig.protocol->CopySnapshot()), text); // a moving level must not split the pages

    const auto live = Wire::BuildControlLiveDocument(kGuid, rig.Poll());
    EXPECT_TRUE(live.starts_with("{\"schema\":\"asfw.controls.live.v1\",\"guid\":\"0x0001660009000001\",\"revision\":"));
    EXPECT_NE(live.find("\"sample\":1,\"lastRead\":0,\"parameters\":[["), std::string::npos);
    EXPECT_NE(live.find("\"meters\":[[1414332416,-9.3999"), std::string::npos);
    EXPECT_LT(live.size(), 2048U);
}
