// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../Model/Topology/State.hpp"
#include "../Model/Topology/Topology.hpp"
#include <DriverKit/IOReturn.h>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ASFW::Audio::Controls {
struct ControlSnapshot {
    AudioModel::Topology topology;
    AudioModel::DeviceState state;
    std::string family;
    uint64_t sequence{};
};
/// The values a device changes on its own (meters, front-panel state), for a
/// caller that polls them. Ids are those of the ControlSnapshot with `revision`.
struct LiveControls {
    uint64_t revision{};
    uint64_t sequence{};           ///< The snapshot's sequence: when it moves, other state changed too.
    uint64_t sample{};             ///< Completed device reads; unchanged means the values are old.
    IOReturn lastRead{kIOReturnSuccess}; ///< How the most recent device read ended.
    std::vector<std::pair<AudioModel::ParameterId, AudioModel::ParameterValue>> parameters;
    std::vector<std::pair<AudioModel::MeterId, double>> meters;
};
/// Controller-queue interface. The protocol owns its provider; every async
/// caller retains the protocol until completion. CopySnapshot never does I/O.
class IControlProvider {
public:
    using Completion = std::function<void(IOReturn, AudioModel::ParameterValue)>;
    virtual ~IControlProvider() = default;
    virtual void Prepare(std::function<void(IOReturn)> done) { done(kIOReturnSuccess); }
    [[nodiscard]] virtual std::optional<ControlSnapshot> CopySnapshot() const = 0;
    /// Copy the latest live values and start one device read for the next call,
    /// unless an operation is already in flight. Never waits; no poll, no traffic.
    [[nodiscard]] virtual IOReturn PollLive(LiveControls&) { return kIOReturnUnsupported; }
    virtual void SetParameter(AudioModel::ParameterId, const AudioModel::ParameterValue&, Completion) = 0;
    virtual void SetRoute(AudioModel::NodeId, AudioModel::PortId, std::optional<AudioModel::PortId>, Completion done) {
        done(kIOReturnUnsupported, false);
    }
};
} // namespace ASFW::Audio::Controls
