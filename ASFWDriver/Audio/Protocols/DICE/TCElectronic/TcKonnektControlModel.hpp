// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2027 ASFireWire Project
//
// TcKonnektControlModel.hpp - Pure translation between Konnekt segment images
// and the ASFW control model. No I/O: the protocol reads segments, hands the
// images here, and writes back the quadlets a parameter change produces.

#pragma once

#include "TcKonnektTypes.hpp"
#include "../../../Controls/IControlProvider.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace ASFW::Audio::DICE::TCElectronic {

/// Cached images of every segment of one device, indexed like ModelSpec::segments.
using SegmentImages = std::vector<std::vector<uint8_t>>;

[[nodiscard]] inline SegmentImages MakeEmptyImages(const ModelSpec& model) {
    SegmentImages images;
    images.reserve(model.segments.size());
    for (const auto& segment : model.segments) images.emplace_back(segment.size, uint8_t{0});
    return images;
}

[[nodiscard]] inline AudioModel::ParameterId ParameterIdFor(size_t fieldIndex) noexcept {
    return AudioModel::ParameterId{kKonnektParameterBase + static_cast<uint32_t>(fieldIndex)};
}

[[nodiscard]] inline std::optional<size_t> FieldIndexFor(const ModelSpec& model, AudioModel::ParameterId id) noexcept {
    if (id.value < kKonnektParameterBase) return std::nullopt;
    const size_t index = id.value - kKonnektParameterBase;
    if (index >= model.fields.size()) return std::nullopt;
    return index;
}

/// Node ids: groups get 100 + index, so they never collide with small endpoint ids.
[[nodiscard]] inline AudioModel::NodeId GroupNode(uint16_t group) noexcept {
    return AudioModel::NodeId{100u + group};
}

namespace detail {

[[nodiscard]] inline double ScaleRaw(int32_t raw, int32_t rawMin, int32_t rawMax,
                                     double valueMin, double valueMax) noexcept {
    const int32_t clamped = std::clamp(raw, rawMin, rawMax);
    if (rawMax == rawMin) return valueMin;
    const double t = double(clamped - rawMin) / double(rawMax - rawMin);
    return valueMin + t * (valueMax - valueMin);
}

[[nodiscard]] inline double ScalarFromRaw(const FieldSpec& f, int32_t raw) noexcept {
    return ScaleRaw(raw, f.rawMin, f.rawMax, f.valueMin, f.valueMax);
}

[[nodiscard]] inline int32_t RawFromScalar(const FieldSpec& f, double value) noexcept {
    if (f.valueMax == f.valueMin) return f.rawMin;
    const double t = (value - f.valueMin) / (f.valueMax - f.valueMin);
    const double raw = double(f.rawMin) + t * double(f.rawMax - f.rawMin);
    return std::clamp(static_cast<int32_t>(std::lround(raw)), f.rawMin, f.rawMax);
}

[[nodiscard]] inline double ScalarStep(const FieldSpec& f) noexcept {
    if (f.rawMax == f.rawMin) return 0.0;
    return (f.valueMax - f.valueMin) / double(f.rawMax - f.rawMin);
}

} // namespace detail

/// Decode one field from the segment images. EnumIndex/EnumValue report the choice's raw value.
[[nodiscard]] inline AudioModel::ParameterValue DecodeField(const FieldSpec& f, const SegmentImages& images) {
    const auto& image = images.at(f.segment);
    const uint32_t q = LoadBE32(image, f.byteOffset);
    switch (f.codec) {
        case FieldCodec::Bool: return q != 0;
        case FieldCodec::BitFlag: return (q & f.mask) != 0;
        case FieldCodec::Scalar: return detail::ScalarFromRaw(f, static_cast<int32_t>(q));
        case FieldCodec::EnumIndex:
            return int64_t(q < f.choices.size() ? f.choices[q].raw : (f.choices.empty() ? 0 : f.choices[0].raw));
        case FieldCodec::EnumValue: {
            const bool known = std::ranges::any_of(f.choices, [q](const EnumChoice& c) { return c.raw == q; });
            return int64_t(known ? q : f.fallback);
        }
    }
    return false;
}

[[nodiscard]] inline bool FieldApplicable(const ModelSpec& model, const FieldSpec& f, const SegmentImages& images) {
    if (f.applicable.fieldIndex < 0) return true;
    const auto& controller = model.fields[static_cast<size_t>(f.applicable.fieldIndex)];
    const auto value = DecodeField(controller, images);
    const auto* selected = std::get_if<int64_t>(&value);
    if (!selected || *selected < 0 || *selected >= 32) return true;
    return (f.applicable.valueMask & (1u << static_cast<uint32_t>(*selected))) != 0;
}

[[nodiscard]] inline AudioModel::ParameterDomain DomainFor(const FieldSpec& f) {
    namespace AM = ASFW::AudioModel;
    switch (f.codec) {
        case FieldCodec::Bool:
        case FieldCodec::BitFlag:
            return AM::BooleanDomain{};
        case FieldCodec::Scalar:
            return AM::ScalarDomain{std::min(f.valueMin, f.valueMax), std::max(f.valueMin, f.valueMax),
                                    detail::ScalarStep(f), f.unit};
        case FieldCodec::EnumIndex:
        case FieldCodec::EnumValue: {
            AM::EnumDomain domain;
            for (const auto& c : f.choices) domain.values.push_back({int64_t(c.raw), c.name});
            return domain;
        }
    }
    return AM::BooleanDomain{};
}

[[nodiscard]] inline double DecodeMeter(const MeterSpec& m, const SegmentImages& images) {
    const auto raw = static_cast<int32_t>(LoadBE32(images.at(m.segment), m.byteOffset));
    return detail::ScaleRaw(raw, m.rawMin, m.rawMax, m.valueMin, m.valueMax);
}

/// Segments to re-read while an app polls.
[[nodiscard]] inline std::vector<uint8_t> LiveSegments(const ModelSpec& model) {
    std::vector<uint8_t> out;
    for (uint8_t i = 0; i < model.segments.size(); ++i) {
        if (model.segments[i].live) out.push_back(i);
    }
    return out;
}

/// The fields and meters of the live segments. No names or domains: cheap enough to build per poll.
inline void DecodeLiveControls(const ModelSpec& model, const SegmentImages& images, Controls::LiveControls& out) {
    out.parameters.clear();
    out.meters.clear();
    for (size_t i = 0; i < model.fields.size(); ++i) {
        const auto& f = model.fields[i];
        if (model.segments[f.segment].live) out.parameters.emplace_back(ParameterIdFor(i), DecodeField(f, images));
    }
    for (size_t i = 0; i < model.meters.size(); ++i) {
        const auto& m = model.meters[i];
        if (!model.segments[m.segment].live) continue;
        out.meters.emplace_back(AudioModel::MeterId{kKonnektMeterBase + static_cast<uint32_t>(i)},
                                DecodeMeter(m, images));
    }
}

/// Build the topology and state for one device from its segment images.
[[nodiscard]] inline Controls::ControlSnapshot BuildKonnektControls(const ModelSpec& model,
                                                                    const SegmentImages& images,
                                                                    uint64_t revision,
                                                                    uint64_t sequence) {
    namespace AM = ASFW::AudioModel;
    Controls::ControlSnapshot result;
    result.family = model.family;
    result.sequence = sequence;
    result.topology.revision = result.state.topologyRevision = revision;
    auto& t = result.topology;
    auto& s = result.state;

    for (uint16_t g = 0; g < model.groups.size(); ++g) {
        // Name carries the TC Near page so an app can lay groups out page by page: "Mixer/Channel Strip 1".
        std::string name = std::string(model.groups[g].page) + "/" + model.groups[g].name;
        t.nodes.push_back({GroupNode(g), std::move(name), AM::ProcessorNode{}});
    }

    for (size_t i = 0; i < model.fields.size(); ++i) {
        const auto& f = model.fields[i];
        const auto id = ParameterIdFor(i);
        t.parameters.push_back({id, GroupNode(f.group), f.semantic, DomainFor(f), f.name,
                                f.readOnly ? AM::ParameterAccess::ReadOnly : AM::ParameterAccess::ReadWrite});
        AM::ParameterState state{DecodeField(f, images)};
        state.applicable = FieldApplicable(model, f, images);
        s.parameters.emplace(id, std::move(state));
    }

    for (size_t i = 0; i < model.meters.size(); ++i) {
        const auto& m = model.meters[i];
        const AM::MeterId id{kKonnektMeterBase + static_cast<uint32_t>(i)};
        t.meters.push_back({id, GroupNode(m.group), AM::MeterSemantic::Level,
                            AM::ScalarDomain{m.valueMin, m.valueMax, std::nullopt, AM::ScalarUnit::Decibels},
                            m.name});
        s.meters.emplace(id, DecodeMeter(m, images));
    }
    return result;
}

/// One quadlet to write, addressed relative to the DICE base (ready for MakeDICEAddress).
struct QuadletWrite {
    uint32_t diceOffset;
    uint32_t value;
};

struct KonnektWrite {
    uint8_t segment{0};
    std::vector<uint8_t> image; ///< The segment as it should read back after the write.
    std::vector<QuadletWrite> quadlets;
};

/// Translate a parameter change into the quadlets that differ from the cached image.
/// Returns nullopt for an unknown id, a read-only field, a wrong value type or an
/// enum value the field does not offer. An unchanged value yields an empty write.
[[nodiscard]] inline std::optional<KonnektWrite> BuildKonnektWrite(const ModelSpec& model,
                                                                   const SegmentImages& images,
                                                                   AudioModel::ParameterId id,
                                                                   const AudioModel::ParameterValue& value) {
    const auto index = FieldIndexFor(model, id);
    if (!index) return std::nullopt;
    const auto& f = model.fields[*index];
    if (f.readOnly || f.segment >= model.segments.size() || !model.segments[f.segment].writable) return std::nullopt;

    KonnektWrite write;
    write.segment = f.segment;
    write.image = images.at(f.segment);
    const uint32_t current = LoadBE32(write.image, f.byteOffset);
    uint32_t next = current;

    switch (f.codec) {
        case FieldCodec::Bool: {
            const auto* b = std::get_if<bool>(&value);
            if (!b) return std::nullopt;
            next = *b ? 1u : 0u;
            break;
        }
        case FieldCodec::BitFlag: {
            const auto* b = std::get_if<bool>(&value);
            if (!b) return std::nullopt;
            next = *b ? (current | f.mask) : (current & ~f.mask);
            break;
        }
        case FieldCodec::Scalar: {
            const auto* d = std::get_if<double>(&value);
            if (!d || !std::isfinite(*d)) return std::nullopt;
            next = static_cast<uint32_t>(detail::RawFromScalar(f, *d));
            break;
        }
        case FieldCodec::EnumIndex: {
            const auto* v = std::get_if<int64_t>(&value);
            if (!v) return std::nullopt;
            const auto it = std::ranges::find_if(f.choices, [&](const EnumChoice& c) { return int64_t(c.raw) == *v; });
            if (it == f.choices.end()) return std::nullopt;
            next = static_cast<uint32_t>(it - f.choices.begin());
            break;
        }
        case FieldCodec::EnumValue: {
            const auto* v = std::get_if<int64_t>(&value);
            if (!v) return std::nullopt;
            const bool offered = std::ranges::any_of(f.choices, [&](const EnumChoice& c) { return int64_t(c.raw) == *v; });
            if (!offered) return std::nullopt;
            next = static_cast<uint32_t>(*v);
            break;
        }
    }

    if (next != current) {
        StoreBE32(write.image, f.byteOffset, next);
        write.quadlets.push_back({kKonnektBaseOffset + model.segments[f.segment].offset + f.byteOffset, next});
    }
    return write;
}

/// The block reads that cover one segment, each at most kKonnektMaxFrameBytes.
struct SegmentRead {
    uint32_t diceOffset;
    uint32_t imageOffset;
    uint32_t size;
};

[[nodiscard]] inline std::vector<SegmentRead> SegmentReads(const SegmentSpec& segment) {
    std::vector<SegmentRead> reads;
    for (uint32_t pos = 0; pos < segment.size; pos += kKonnektMaxFrameBytes) {
        reads.push_back({kKonnektBaseOffset + segment.offset + pos, pos,
                         std::min(kKonnektMaxFrameBytes, segment.size - pos)});
    }
    return reads;
}

/// Segments whose notify flag is set in a DICE notification word.
[[nodiscard]] inline std::vector<uint8_t> NotifiedSegments(const ModelSpec& model, uint32_t notification) {
    std::vector<uint8_t> out;
    for (uint8_t i = 0; i < model.segments.size(); ++i) {
        if (model.segments[i].notifyFlag != 0 && (notification & model.segments[i].notifyFlag) != 0) out.push_back(i);
    }
    return out;
}

} // namespace ASFW::Audio::DICE::TCElectronic
