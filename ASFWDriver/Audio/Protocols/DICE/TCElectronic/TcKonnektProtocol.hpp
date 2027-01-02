// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2027 ASFireWire Project
//
// TcKonnektProtocol.hpp - TC Electronic Konnekt series: generic TCAT streaming
// plus the Konnekt control segments as an ASFW control provider.
//
// Streaming is the generic DICE path (the Konnekt units pass the DICE identity
// rule and already come up as generic DICE). This class adds what TC Near did:
// the vendor controls in the segment space at DICE 0x00a01000, described per
// model by a table (TcKonnektDesktop6.hpp, ...).
// Reference: snd-firewire-ctl-services protocols/dice/src/tcelectronic*
// (read as a behavioural source; no code copied).

#pragma once

#include "TcKonnektControlModel.hpp"
#include "../TCAT/DICETcatProtocol.hpp"
#include "../../IDeviceProtocol.hpp"
#include "../../../Controls/IControlProvider.hpp"

#include <deque>
#include <functional>
#include <memory>
#include <optional>

namespace ASFW::Audio::DICE::TCElectronic {

/// TC Electronic OUI (Linux dice.c OUI_TCELECTRONIC).
inline constexpr uint32_t kTcElectronicOui = 0x000166;

/// The control table for a Konnekt product id (GUID bits [31:22]), or null.
[[nodiscard]] const ModelSpec* FindKonnektModel(uint32_t productId) noexcept;

/// True when a DICE GUID belongs to a Konnekt model this module has a table for.
[[nodiscard]] bool IsSupportedKonnektGuid(uint64_t guid) noexcept;

class TcKonnektProtocol final : public Audio::IDeviceProtocol,
                                public Controls::IControlProvider {
public:
    TcKonnektProtocol(const ModelSpec& model,
                      Protocols::Ports::FireWireBusOps& busOps,
                      Protocols::Ports::FireWireBusInfo& busInfo,
                      Discovery::DeviceRegistry& routeRegistry,
                      const Discovery::DeviceRouteToken& route,
                      ::ASFW::IRM::IRMClient* irmClient,
                      DiceWaitClock& waitClock,
                      DiceNotificationRouter* notifications,
                      Scheduling::ITimerScheduler* preparationScheduler = nullptr);
    ~TcKonnektProtocol() override;

    // --- IDeviceProtocol: streaming is the generic TCAT core -------------------
    IOReturn Initialize() override { return tcat_.Initialize(); }
    IOReturn Shutdown() override;
    const char* GetName() const override { return model_.name; }
    bool HasMixer() const override { return true; }
    Audio::FamilyDriver* AsFamilyDriver() noexcept override { return tcat_.AsFamilyDriver(); }
    bool GetRuntimeAudioStreamCaps(AudioStreamRuntimeCaps& outCaps) const override {
        return tcat_.GetRuntimeAudioStreamCaps(outCaps);
    }
    std::shared_ptr<const std::vector<Runtime::RateFormation>> RateFormations() const override {
        return tcat_.RateFormations();
    }
    void ReadRateObservation(std::function<void(IOReturn, RateHardwareObservation)> callback) override {
        tcat_.ReadRateObservation(std::move(callback));
    }
    bool GetChannelLabels(std::vector<std::string>& inNames, std::vector<std::string>& outNames) const override {
        return tcat_.GetChannelLabels(inNames, outNames);
    }
    bool CopyDiceReceiverLock(Diagnostics::DiceLockSnapshot& out) const override {
        return tcat_.CopyDiceReceiverLock(out);
    }
    IOReturn RequestDiceReceiverDump(bool fifoEvents) override { return tcat_.RequestDiceReceiverDump(fifoEvents); }
    bool CopyDiceReceiverDump(Diagnostics::DiceReceiverDumpSnapshot& out) const override {
        return tcat_.CopyDiceReceiverDump(out);
    }
    void EnsureRuntimeStreamGeometry(std::function<void(IOReturn)> callback) override {
        tcat_.EnsureRuntimeStreamGeometry(std::move(callback));
    }
    void CancelPendingPreparation() override { tcat_.CancelPendingPreparation(); }
    IOReturn StopDuplex() override { return tcat_.StopDuplex(); }
    void UpdateRuntimeContext(const Discovery::DeviceRouteToken& route,
                              std::shared_ptr<ASFW::AVC::IAvcUnit> avcUnit) override;

    // --- Controls -----------------------------------------------------------------
    Controls::IControlProvider* Controls() noexcept override { return this; }
    void Prepare(std::function<void(IOReturn)> done) override;
    [[nodiscard]] std::optional<Controls::ControlSnapshot> CopySnapshot() const override;
    [[nodiscard]] IOReturn PollLive(Controls::LiveControls& out) override;
    void SetParameter(AudioModel::ParameterId id, const AudioModel::ParameterValue& value,
                      Completion done) override;

    /// Re-read the segments a DICE notification names (device-side changes:
    /// front-panel knobs, the scene button). Safe to call with any word.
    void HandleNotification(uint32_t notification);

    [[nodiscard]] const ModelSpec& Model() const noexcept { return model_; }

private:
    using VoidCallback = std::function<void(IOReturn)>;

    struct SegmentReadState;

    void ReadSegment(uint8_t segment, VoidCallback done);
    void ContinueSegmentRead(std::shared_ptr<SegmentReadState> state);
    void ReadSegments(std::vector<uint8_t> segments, VoidCallback done);
    void WriteQuadlets(std::vector<QuadletWrite> quadlets, VoidCallback done);
    bool CommitControls();
    void FinishWrite(AudioModel::ParameterId id, Completion done);

    void QueueControl(std::function<void(TcKonnektProtocol&)> op, Completion refuse);
    void ReleaseControl();
    void ResetControls();

    const ModelSpec& model_;
    TCAT::DICETcatProtocol tcat_;
    Discovery::DeviceRouteToken route_;

    SegmentImages images_;
    std::optional<Controls::ControlSnapshot> snapshot_;
    bool imagesChanged_{false}; ///< A field-bearing image differs from snapshot_.
    uint64_t liveSample_{0};
    IOReturn liveStatus_{kIOReturnSuccess};
    bool controlsReady_{false};
    bool controlBusy_{false};
    uint64_t controlsEpoch_{0};
    static constexpr size_t kMaxControlWaiters = 16;
    std::deque<std::function<void()>> controlWaiters_;
};

} // namespace ASFW::Audio::DICE::TCElectronic
