// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2027 ASFireWire Project
//
// TcKonnektTypes.hpp - Table-driven description of TC Electronic Konnekt controls.
//
// Every Konnekt model exposes its state as a handful of "segments" in the
// vendor address space at DICE offset 0x00a01000. A segment is an array of
// big-endian quadlets; each control is one field at a fixed byte offset in a
// segment. Reference: snd-firewire-ctl-services, protocols/dice/src/tcelectronic.rs
// (BASE_OFFSET, TcKonnektSegment) and tcelectronic/desktop.rs (Desktop Konnekt 6),
// read as a behavioural source; no code copied.
//
// A model is therefore data, not code: segment specs, field specs and the
// groups the fields are shown in. The control model (TcKonnektControlModel.hpp)
// turns that data into an ASFW ControlSnapshot and into quadlet writes.

#pragma once

#include "../../../Model/Topology/Meter.hpp"
#include "../../../Model/Topology/Parameter.hpp"

#include <cstdint>
#include <span>

namespace ASFW::Audio::DICE::TCElectronic {

/// Offset of the Konnekt vendor space inside the DICE address space (tcelectronic.rs BASE_OFFSET).
inline constexpr uint32_t kKonnektBaseOffset = 0x00a01000;

/// Largest single asynchronous block read/write the DICE firmware accepts (tcat.rs MAX_FRAME_SIZE).
inline constexpr uint32_t kKonnektMaxFrameBytes = 512;

/// Parameter ids are 'TK' followed by the field's index in its model table.
inline constexpr uint32_t kKonnektParameterBase = 0x544B0000;
/// Meter ids share the prefix: 'TM' plus the meter's index.
inline constexpr uint32_t kKonnektMeterBase = 0x544D0000;

struct SegmentSpec {
    const char* name;
    uint32_t offset;     ///< Relative to kKonnektBaseOffset.
    uint32_t size;       ///< Bytes, a multiple of 4.
    uint32_t notifyFlag; ///< Bit in the DICE notification word when the device changed it.
    bool writable;
    bool live{false};    ///< Changes without the app asking: re-read while an app polls.
};

enum class FieldCodec : uint8_t {
    Bool,        ///< Quadlet != 0.
    BitFlag,     ///< (quadlet & mask) != 0; other bits preserved on write.
    Scalar,      ///< Signed quadlet, mapped linearly rawMin..rawMax -> valueMin..valueMax.
    EnumIndex,   ///< Quadlet is the index into `choices` (serialize_position in the Linux code).
    EnumValue,   ///< Quadlet is one of `choices[i].raw`; unknown values fall back to `fallback`.
};

struct EnumChoice {
    uint32_t raw;
    const char* name;
};

/// The field is only meaningful while another enum field holds one of the listed values
/// (e.g. the Mic+Inst channel strip only applies in the Mic+Inst scene).
struct Applicability {
    int16_t fieldIndex{-1}; ///< -1: always applicable.
    uint32_t valueMask{0};  ///< Bit n set: applicable when that field's enum value is n.
};

struct FieldSpec {
    const char* name;
    uint16_t group;     ///< Index into the model's groups.
    uint8_t segment;    ///< Index into the model's segments.
    uint16_t byteOffset;
    FieldCodec codec;
    AudioModel::ParameterSemantic semantic{AudioModel::ParameterSemantic::Unknown};
    bool readOnly{false};

    // BitFlag
    uint32_t mask{0};

    // Scalar
    int32_t rawMin{0};
    int32_t rawMax{0};
    double valueMin{0};
    double valueMax{0};
    AudioModel::ScalarUnit unit{AudioModel::ScalarUnit::Generic};

    // EnumIndex / EnumValue
    std::span<const EnumChoice> choices{};
    uint32_t fallback{0}; ///< EnumValue: raw value reported when the quadlet matches no choice.

    Applicability applicable{};
};

/// A meter is a read-only scalar in a (usually not writable) segment.
struct MeterSpec {
    const char* name;
    uint16_t group;
    uint8_t segment;
    uint16_t byteOffset;
    int32_t rawMin;
    int32_t rawMax;
    double valueMin;
    double valueMax;
};

/// A group becomes one node in the control topology: one panel section.
struct GroupSpec {
    const char* name;
    const char* page; ///< The TC Near page the section lives on ("Mixer", "Setup", ...).
};

struct ModelSpec {
    const char* name;   ///< Product name.
    const char* family; ///< ControlSnapshot::family.
    uint32_t modelId;   ///< Config ROM model id.
    std::span<const SegmentSpec> segments;
    std::span<const GroupSpec> groups;
    std::span<const FieldSpec> fields;
    std::span<const MeterSpec> meters;
};

// ---------------------------------------------------------------------------
// Big-endian quadlet access
// ---------------------------------------------------------------------------

[[nodiscard]] inline uint32_t LoadBE32(std::span<const uint8_t> raw, uint32_t offset) noexcept {
    if (offset + 4 > raw.size()) return 0;
    return (uint32_t{raw[offset]} << 24) | (uint32_t{raw[offset + 1]} << 16) |
           (uint32_t{raw[offset + 2]} << 8) | uint32_t{raw[offset + 3]};
}

inline void StoreBE32(std::span<uint8_t> raw, uint32_t offset, uint32_t value) noexcept {
    if (offset + 4 > raw.size()) return;
    raw[offset] = static_cast<uint8_t>(value >> 24);
    raw[offset + 1] = static_cast<uint8_t>(value >> 16);
    raw[offset + 2] = static_cast<uint8_t>(value >> 8);
    raw[offset + 3] = static_cast<uint8_t>(value);
}

} // namespace ASFW::Audio::DICE::TCElectronic
