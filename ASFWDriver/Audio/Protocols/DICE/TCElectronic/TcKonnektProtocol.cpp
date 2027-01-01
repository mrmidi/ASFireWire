// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2027 ASFireWire Project
//
// TcKonnektProtocol.cpp - Konnekt control segments over the generic TCAT core.
// Control flow follows OrpheusProtocol: one control operation at a time, every
// write read back from the device before it is reported, changes published
// through ControlNotifications.

#include "TcKonnektProtocol.hpp"
#include "TcKonnektDesktop6.hpp"
#include "../../../Controls/ControlNotifications.hpp"
#include "../../../Model/Topology/Validate.hpp"
#include "../../../../Logging/Logging.hpp"

#include <algorithm>
#include <bit>
#include <utility>

namespace ASFW::Audio::DICE::TCElectronic {

namespace {

constexpr const ModelSpec* kModels[] = {
    &Desktop6::kModel,
};

[[nodiscard]] uint32_t OuiOf(uint64_t guid) noexcept { return static_cast<uint32_t>(guid >> 40U); }
// DICE GUID layout (DiceIdentity.hpp): [31:22] is the product, equal to the unit model id.
[[nodiscard]] uint32_t ProductOf(uint64_t guid) noexcept {
    return (static_cast<uint32_t>(guid) >> 22U) & 0x3ffU;
}

} // namespace

const ModelSpec* FindKonnektModel(uint32_t productId) noexcept {
    for (const auto* model : kModels) {
        if (model->modelId == productId) return model;
    }
    return nullptr;
}

bool IsSupportedKonnektGuid(uint64_t guid) noexcept {
    return OuiOf(guid) == kTcElectronicOui && FindKonnektModel(ProductOf(guid)) != nullptr;
}

TcKonnektProtocol::TcKonnektProtocol(const ModelSpec& model,
                                     Protocols::Ports::FireWireBusOps& busOps,
                                     Protocols::Ports::FireWireBusInfo& busInfo,
                                     Discovery::DeviceRegistry& routeRegistry,
                                     const Discovery::DeviceRouteToken& route,
                                     ::ASFW::IRM::IRMClient* irmClient,
                                     DiceWaitClock& waitClock,
                                     DiceNotificationRouter* notifications,
                                     Scheduling::ITimerScheduler* preparationScheduler)
    : model_(model),
      tcat_(busOps, busInfo, routeRegistry, route, irmClient, waitClock, notifications,
            TCAT::DICETcatRuntimePolicy{}, preparationScheduler),
      route_(route),
      images_(MakeEmptyImages(model)) {
    ASFW_LOG(DICE, "TcKonnektProtocol (%s) created for GUID=0x%016llx node=0x%04x",
             model_.name, route.guid, route.nodeId);
}

TcKonnektProtocol::~TcKonnektProtocol() {
    ResetControls();
}

IOReturn TcKonnektProtocol::Shutdown() {
    ResetControls();
    return tcat_.Shutdown();
}

void TcKonnektProtocol::UpdateRuntimeContext(const Discovery::DeviceRouteToken& route,
                                             std::shared_ptr<ASFW::AVC::IAvcUnit> avcUnit) {
    if (route_ != route) {
        // A bus reset or rebind: cached images were never confirmed on the new route.
        ResetControls();
        route_ = route;
    }
    tcat_.UpdateRuntimeContext(route, std::move(avcUnit));
}

std::optional<Controls::ControlSnapshot> TcKonnektProtocol::CopySnapshot() const {
    return controlsReady_ ? snapshot_ : std::nullopt;
}

// ---------------------------------------------------------------------------
// Register I/O
// ---------------------------------------------------------------------------

void TcKonnektProtocol::ReadSegment(uint8_t segment, VoidCallback done) {
    auto self = std::static_pointer_cast<TcKonnektProtocol>(weak_from_this().lock());
    if (!self || segment >= model_.segments.size()) { done(kIOReturnNotReady); return; }

    struct State {
        std::vector<SegmentRead> reads;
        size_t next{0};
        std::vector<uint8_t> image;
        uint8_t segment{0};
        uint64_t epoch{0};
        VoidCallback done;
    };
    auto state = std::make_shared<State>();
    state->reads = SegmentReads(model_.segments[segment]);
    state->image.assign(model_.segments[segment].size, 0);
    state->segment = segment;
    state->epoch = controlsEpoch_;
    state->done = std::move(done);

    auto step = std::make_shared<std::function<void()>>();
    *step = [self, state, step] {
        if (state->epoch != self->controlsEpoch_) { state->done(kIOReturnAborted); return; }
        if (state->next == state->reads.size()) {
            self->images_[state->segment] = std::move(state->image);
            state->done(kIOReturnSuccess);
            return;
        }
        const auto read = state->reads[state->next];
        (void)self->tcat_.IO().ReadBlock(
            MakeDICEAddress(read.diceOffset), read.size,
            [self, state, step, read](Async::AsyncStatus status, std::span<const uint8_t> payload) {
                if (status != Async::AsyncStatus::kSuccess || payload.size() < read.size) {
                    state->done(status == Async::AsyncStatus::kSuccess
                                    ? kIOReturnUnderrun
                                    : Protocols::Ports::MapAsyncStatusToIOReturn(status));
                    return;
                }
                std::copy_n(payload.begin(), read.size, state->image.begin() + read.imageOffset);
                ++state->next;
                (*step)();
            });
    };
    (*step)();
}

void TcKonnektProtocol::ReadSegments(std::vector<uint8_t> segments, VoidCallback done) {
    auto self = std::static_pointer_cast<TcKonnektProtocol>(weak_from_this().lock());
    if (!self) { done(kIOReturnNotReady); return; }
    if (segments.empty()) { done(kIOReturnSuccess); return; }
    const uint8_t first = segments.front();
    segments.erase(segments.begin());
    ReadSegment(first, [self, rest = std::move(segments), done = std::move(done)](IOReturn status) mutable {
        if (status != kIOReturnSuccess) { done(status); return; }
        self->ReadSegments(std::move(rest), std::move(done));
    });
}

void TcKonnektProtocol::WriteQuadlets(std::vector<QuadletWrite> quadlets, VoidCallback done) {
    auto self = std::static_pointer_cast<TcKonnektProtocol>(weak_from_this().lock());
    if (!self) { done(kIOReturnNotReady); return; }
    if (quadlets.empty()) { done(kIOReturnSuccess); return; }
    const auto first = quadlets.front();
    quadlets.erase(quadlets.begin());
    (void)tcat_.IO().WriteQuadBE(
        MakeDICEAddress(first.diceOffset), first.value,
        [self, rest = std::move(quadlets), done = std::move(done)](Async::AsyncStatus status) mutable {
            if (status != Async::AsyncStatus::kSuccess) {
                done(Protocols::Ports::MapAsyncStatusToIOReturn(status));
                return;
            }
            self->WriteQuadlets(std::move(rest), std::move(done));
        });
}

// ---------------------------------------------------------------------------
// Control provider
// ---------------------------------------------------------------------------

void TcKonnektProtocol::Prepare(std::function<void(IOReturn)> done) {
    if (controlsReady_) { done(kIOReturnSuccess); return; }
    if (controlBusy_) { done(kIOReturnNotReady); return; }
    auto self = std::static_pointer_cast<TcKonnektProtocol>(weak_from_this().lock());
    if (!self) { done(kIOReturnNotReady); return; }

    controlBusy_ = true;
    const auto epoch = controlsEpoch_;
    std::vector<uint8_t> all;
    for (uint8_t i = 0; i < model_.segments.size(); ++i) all.push_back(i);

    ReadSegments(std::move(all), [self, epoch, done = std::move(done)](IOReturn status) {
        if (epoch != self->controlsEpoch_) { done(kIOReturnAborted); return; }
        if (status == kIOReturnSuccess) {
            self->controlsReady_ = true;
            if (!self->CommitControls()) {
                self->controlsReady_ = false;
                status = kIOReturnError;
            }
        } else {
            ASFW_LOG_ERROR(DICE, "[TcKonnekt] reading %s control segments failed: 0x%x",
                           self->model_.name, status);
        }
        self->ReleaseControl();
        done(status);
    });
}

void TcKonnektProtocol::SetParameter(AudioModel::ParameterId id,
                                     const AudioModel::ParameterValue& value,
                                     Completion done) {
    if (!controlsReady_) { done(kIOReturnNotReady, false); return; }
    if (controlBusy_) {
        QueueControl([id, value, done](TcKonnektProtocol& self) { self.SetParameter(id, value, done); }, done);
        return;
    }
    auto self = std::static_pointer_cast<TcKonnektProtocol>(weak_from_this().lock());
    if (!self) { done(kIOReturnNotReady, false); return; }

    auto write = BuildKonnektWrite(model_, images_, id, value);
    if (!write) { done(kIOReturnBadArgument, false); return; }

    controlBusy_ = true;
    const auto epoch = controlsEpoch_;
    const uint8_t segment = write->segment;

    // Write only the quadlets that differ (Linux update_partial_segment), then
    // read the whole segment back: the device may clamp or refuse a value.
    WriteQuadlets(std::move(write->quadlets), [self, epoch, id, segment, done](IOReturn status) {
        if (epoch != self->controlsEpoch_) { done(kIOReturnAborted, false); return; }
        self->ReadSegment(segment, [self, epoch, id, status, done](IOReturn readStatus) {
            if (epoch != self->controlsEpoch_) { done(kIOReturnAborted, false); return; }
            if (readStatus == kIOReturnSuccess) (void)self->CommitControls();
            if (status != kIOReturnSuccess || readStatus != kIOReturnSuccess) {
                self->ReleaseControl();
                done(status != kIOReturnSuccess ? status : readStatus, false);
                return;
            }
            self->FinishWrite(id, done);
        });
    });
}

void TcKonnektProtocol::FinishWrite(AudioModel::ParameterId id, Completion done) {
    ReleaseControl();
    const auto found = snapshot_->state.parameters.find(id);
    if (found == snapshot_->state.parameters.end()) { done(kIOReturnError, false); return; }
    done(kIOReturnSuccess, found->second.value);
}

void TcKonnektProtocol::HandleNotification(uint32_t notification) {
    if (!controlsReady_) return;
    auto segments = NotifiedSegments(model_, notification);
    if (segments.empty()) return;
    if (controlBusy_) {
        QueueControl([notification](TcKonnektProtocol& self) { self.HandleNotification(notification); },
                     [](IOReturn, AudioModel::ParameterValue) {});
        return;
    }
    auto self = std::static_pointer_cast<TcKonnektProtocol>(weak_from_this().lock());
    if (!self) return;
    controlBusy_ = true;
    const auto epoch = controlsEpoch_;
    ReadSegments(std::move(segments), [self, epoch](IOReturn status) {
        if (epoch != self->controlsEpoch_) return;
        if (status == kIOReturnSuccess) (void)self->CommitControls();
        self->ReleaseControl();
    });
}

bool TcKonnektProtocol::CommitControls() {
    namespace AM = ASFW::AudioModel;
    namespace C = ASFW::Audio::Controls;
    auto next = BuildKonnektControls(model_, images_, route_.routeEpoch, snapshot_ ? snapshot_->sequence : 0);
    if (!AM::validate(next.topology) || !AM::validateState(next.topology, next.state)) {
        ASFW_LOG_ERROR(DICE, "[TcKonnekt] %s control snapshot failed validation", model_.name);
        return false;
    }
    if (!snapshot_ || snapshot_->topology.revision != next.topology.revision) {
        const bool rebound = snapshot_.has_value();
        if (rebound) next.sequence = C::ControlNotifications::Shared().NextSequence();
        snapshot_ = std::move(next);
        if (rebound) C::ControlNotifications::Shared().Publish({route_.guid, snapshot_->topology.revision,
                                                                snapshot_->sequence, 0, 4, 0});
        return true;
    }

    // Same topology: publish value changes, or one metadata event when applicability moved.
    bool metadata = false;
    std::vector<C::ParameterChanged> events;
    for (const auto& [id, state] : next.state.parameters) {
        const auto old = snapshot_->state.parameters.find(id);
        if (old == snapshot_->state.parameters.end()) { metadata = true; continue; }
        if (old->second.applicable != state.applicable || old->second.domainOverride != state.domainOverride) {
            metadata = true;
        }
        if (old->second.value == state.value) continue;
        C::ParameterChanged event{route_.guid, next.topology.revision, 0, id.value, 0, 0};
        std::visit([&](const auto& v) {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, bool>) { event.kind = 0; event.bits = v; }
            else if constexpr (std::is_same_v<T, double>) { event.kind = 1; event.bits = std::bit_cast<uint64_t>(v); }
            else if constexpr (std::is_same_v<T, int64_t>) { event.kind = 2; event.bits = static_cast<uint64_t>(v); }
        }, state.value);
        events.push_back(event);
    }
    if (metadata) events = {{route_.guid, next.topology.revision, 0, 0, 4, 0}};
    for (auto& event : events) event.sequence = next.sequence = C::ControlNotifications::Shared().NextSequence();
    snapshot_ = std::move(next);
    for (const auto& event : events) C::ControlNotifications::Shared().Publish(event);
    return true;
}

void TcKonnektProtocol::QueueControl(std::function<void(TcKonnektProtocol&)> op, Completion refuse) {
    if (controlWaiters_.size() >= kMaxControlWaiters) { refuse(kIOReturnBusy, false); return; }
    controlWaiters_.push_back([weak = weak_from_this(), op = std::move(op), refuse = std::move(refuse)] {
        const auto owner = weak.lock();
        if (!owner) { refuse(kIOReturnAborted, false); return; }
        op(*static_cast<TcKonnektProtocol*>(owner.get()));
    });
}

void TcKonnektProtocol::ReleaseControl() {
    controlBusy_ = false;
    while (!controlBusy_ && !controlWaiters_.empty()) {
        auto next = std::move(controlWaiters_.front());
        controlWaiters_.pop_front();
        next();
    }
}

void TcKonnektProtocol::ResetControls() {
    controlsReady_ = false;
    ++controlsEpoch_;
    controlBusy_ = false;
    images_ = MakeEmptyImages(model_);
    auto waiters = std::move(controlWaiters_);
    controlWaiters_.clear();
    for (auto& waiter : waiters) waiter();
}

} // namespace ASFW::Audio::DICE::TCElectronic
