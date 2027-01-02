// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2027 ASFireWire Project
//
// TcKonnektDesktop6.hpp - Control table for the TC Electronic Desktop Konnekt 6.
//
// Register layout: snd-firewire-ctl-services, protocols/dice/src/tcelectronic/desktop.rs
// (Desktopk6Protocol segments) and runtime/dice/src/tcelectronic/desktopk6_model.rs
// (value ranges), read as a behavioural source; no code copied. Offsets and dB
// scales that differ from it were captured on hardware. Groups follow the pages of TC Near: Mixer and Setup.
//
// Not covered yet: the M40 reverb parameters shown on TC Near's Mixer page
// (Hall/Room/Plate, pre-delay, decay, hi colour, mix, power) and the Setup
// page's "Disable reverb". The Linux reference does not map them for this
// model; a register capture from the hardware is needed.

#pragma once

#include "TcKonnektTypes.hpp"

#include <array>

namespace ASFW::Audio::DICE::TCElectronic::Desktop6 {

namespace AM = ASFW::AudioModel;

inline constexpr uint32_t kModelId = 0x000024; // dice.c: TC Electronic Desktop Konnekt 6

enum Segment : uint8_t { HwState, Config, Mixer, Panel, Meter };

// Live: what the unit's own knobs and buttons change, and the meters. The meter
// segment has no notify flag, so reading it is the only way to follow it.
inline constexpr std::array kSegments{
    SegmentSpec{"hardware-state", 0x0008, 144, 0x00010000, true, true},
    SegmentSpec{"configuration", 0x0098, 32, 0x00020000, true},
    SegmentSpec{"mixer-state", 0x00b8, 688, 0x00040000, true},
    SegmentSpec{"hardware-panel", 0x2008, 64, 0x00080000, true, true},
    SegmentSpec{"hardware-meter", 0x20e4, 92, 0, false, true},
};

enum Group : uint16_t {
    ControlPanel, Strip1, Strip2, StereoStrip, ReverbPanel,
    Output, Headphones, ReverbOutput, Utility, StandaloneClock,
    HardwarePanel, Meters,
};

inline constexpr std::array kGroups{
    GroupSpec{"Control Panel", "Mixer"},
    GroupSpec{"Channel Strip 1", "Mixer"},
    GroupSpec{"Channel Strip 2", "Mixer"},
    GroupSpec{"Stereo In", "Mixer"},
    GroupSpec{"Reverb Panel", "Mixer"},
    GroupSpec{"Output", "Setup"},
    GroupSpec{"Headphones", "Setup"},
    GroupSpec{"Reverb Output", "Setup"},
    GroupSpec{"Utility", "Setup"},
    GroupSpec{"Stand Alone Clock", "Setup"},
    GroupSpec{"Hardware Panel", "About"},
    GroupSpec{"Meters", "Mixer"},
};

// desktop.rs METER_TARGETS / INPUT_SCENES order (serialize_position).
inline constexpr std::array kMeterTargets{
    EnumChoice{0, "Input"}, EnumChoice{1, "Pre"}, EnumChoice{2, "Post"},
};
inline constexpr std::array kScenes{
    EnumChoice{0, "Mic + Inst"}, EnumChoice{1, "Inst + Inst"}, EnumChoice{2, "Stereo In"},
};
// desktop.rs serialize_hp_src: Stream23 -> 0x05, Mixer01 -> 0x0b; anything else reads as Mixer01.
inline constexpr std::array kHeadphoneSources{
    EnumChoice{0x0b, "Main Mix"}, EnumChoice{0x05, "DAW (FireWire 3+4)"},
};
// tcelectronic.rs serialize_standalone_clock_rate.
inline constexpr std::array kStandaloneRates{
    EnumChoice{1, "44.1 kHz"}, EnumChoice{2, "48 kHz"}, EnumChoice{3, "88.2 kHz"}, EnumChoice{4, "96 kHz"},
};
// tcelectronic.rs FW_LED_STATES order.
inline constexpr std::array kFireWireLed{
    EnumChoice{0, "Off"}, EnumChoice{1, "On"}, EnumChoice{2, "Blink Slow"}, EnumChoice{3, "Blink Fast"},
};

// Field indices that others depend on.
inline constexpr int16_t kSceneField = 0;

inline constexpr uint32_t kSceneMicInst = 1u << 0;
inline constexpr uint32_t kSceneDualInst = 1u << 1;
inline constexpr uint32_t kSceneStereo = 1u << 2;

namespace detail {
// -1000..0 is 0.1 dB steps: -100.0..0.0 dB (checked on hardware against TC Near; Linux LEVEL_TLV maps it to -94..0).
constexpr FieldSpec Level(const char* name, uint16_t group, uint16_t offset, uint32_t scenes) {
    return {.name = name, .group = group, .segment = Mixer, .byteOffset = offset,
            .codec = FieldCodec::Scalar, .semantic = AM::ParameterSemantic::Level,
            .rawMin = -1000, .rawMax = 0, .valueMin = -100.0, .valueMax = 0.0,
            .unit = AM::ScalarUnit::Decibels, .applicable = {kSceneField, scenes}};
}
constexpr FieldSpec Pan(const char* name, uint16_t group, uint16_t offset, uint32_t scenes,
                        AM::ParameterSemantic semantic = AM::ParameterSemantic::Pan) {
    return {.name = name, .group = group, .segment = Mixer, .byteOffset = offset,
            .codec = FieldCodec::Scalar, .semantic = semantic,
            .rawMin = -50, .rawMax = 50, .valueMin = -50.0, .valueMax = 50.0,
            .applicable = {kSceneField, scenes}};
}
constexpr FieldSpec Flag(const char* name, uint16_t group, uint8_t segment, uint16_t offset,
                         AM::ParameterSemantic semantic = AM::ParameterSemantic::Unknown,
                         Applicability applicable = {}) {
    return {.name = name, .group = group, .segment = segment, .byteOffset = offset,
            .codec = FieldCodec::Bool, .semantic = semantic, .applicable = applicable};
}
} // namespace detail

inline constexpr std::array kFields{
    // --- Mixer page: Control Panel -------------------------------------------------
    /* 0 */ FieldSpec{.name = "Scene", .group = ControlPanel, .segment = HwState, .byteOffset = 20,
                      .codec = FieldCodec::EnumIndex, .semantic = AM::ParameterSemantic::Source,
                      .choices = kScenes},

    // --- Channel strip 1: Mic 1 (Mic + Inst) or Inst 1 (Inst + Inst) ---------------
    detail::Level("Mic 1 Level", Strip1, 12, kSceneMicInst),
    detail::Pan("Mic 1 Pan", Strip1, 16, kSceneMicInst),
    detail::Level("Mic 1 Send", Strip1, 20, kSceneMicInst),
    detail::Flag("Mic 1 48V", Strip1, HwState, 52, AM::ParameterSemantic::PhantomPower,
                 {kSceneField, kSceneMicInst}),
    detail::Flag("Mic 1 Boost", Strip1, HwState, 56, AM::ParameterSemantic::Unknown,
                 {kSceneField, kSceneMicInst}),
    detail::Level("Inst 1 Level", Strip1, 228, kSceneDualInst),
    detail::Pan("Inst 1 Pan", Strip1, 232, kSceneDualInst),
    detail::Level("Inst 1 Send", Strip1, 236, kSceneDualInst),

    // --- Channel strip 2: Inst 2 in both instrument scenes -------------------------
    detail::Level("Inst 2 Level", Strip2, 28, kSceneMicInst),
    detail::Pan("Inst 2 Pan", Strip2, 32, kSceneMicInst),
    detail::Level("Inst 2 Send", Strip2, 36, kSceneMicInst),
    detail::Level("Inst 2 Level (Inst + Inst)", Strip2, 244, kSceneDualInst),
    detail::Pan("Inst 2 Pan (Inst + Inst)", Strip2, 248, kSceneDualInst),
    detail::Level("Inst 2 Send (Inst + Inst)", Strip2, 252, kSceneDualInst),

    // --- Stereo In strip ------------------------------------------------------------
    detail::Level("Stereo In Level", StereoStrip, 444, kSceneStereo),
    detail::Pan("Stereo In Balance", StereoStrip, 448, kSceneStereo, AM::ParameterSemantic::Balance),
    detail::Level("Stereo In Send", StereoStrip, 452, kSceneStereo),

    // --- Reverb panel: what the Linux reference maps ---------------------------------
    detail::Flag("Reverb LED", ReverbPanel, Panel, 16),

    // --- Setup page: Output -----------------------------------------------------------
    detail::Flag("Speaker Dim", Output, HwState, 12, AM::ParameterSemantic::Dim),
    // -1000..-60 in the same 0.1 dB steps as the levels: -100.0..-6.0 dB
    // (desktopk6_model.rs DIM_LEVEL_TLV has the same range but maps it to -94..-6).
    FieldSpec{.name = "Speaker Dim Level", .group = Output, .segment = HwState, .byteOffset = 16,
              .codec = FieldCodec::Scalar, .semantic = AM::ParameterSemantic::Level,
              .rawMin = -1000, .rawMax = -60, .valueMin = -100.0, .valueMax = -6.0,
              .unit = AM::ScalarUnit::Decibels},
    detail::Flag("Main Output Mono", Output, HwState, 4),
    FieldSpec{.name = "Meter Source", .group = Output, .segment = HwState, .byteOffset = 0,
              .codec = FieldCodec::EnumIndex, .semantic = AM::ParameterSemantic::Source,
              .choices = kMeterTargets},

    // --- Setup page: Headphones -------------------------------------------------------
    FieldSpec{.name = "Headphone Source", .group = Headphones, .segment = Mixer, .byteOffset = 648,
              .codec = FieldCodec::EnumValue, .semantic = AM::ParameterSemantic::Source,
              .choices = kHeadphoneSources, .fallback = 0x0b},
    detail::Flag("Big Knob Controls Headphones", Headphones, HwState, 8),

    // --- Setup page: Reverb output ------------------------------------------------------
    FieldSpec{.name = "Reverb To Main Output", .group = ReverbOutput, .segment = HwState, .byteOffset = 28,
              .codec = FieldCodec::BitFlag, .mask = 0x00000001},
    FieldSpec{.name = "Reverb To Phones Output", .group = ReverbOutput, .segment = HwState, .byteOffset = 28,
              .codec = FieldCodec::BitFlag, .mask = 0x00000002},

    // --- Setup page: Utility ------------------------------------------------------------
    detail::Flag("Master Level Backlight", Utility, HwState, 32),

    // --- Setup page: Stand-alone clock ---------------------------------------------------
    FieldSpec{.name = "Stand Alone Sample Rate", .group = StandaloneClock, .segment = Config, .byteOffset = 4,
              .codec = FieldCodec::EnumValue, .semantic = AM::ParameterSemantic::Unknown,
              .choices = kStandaloneRates, .fallback = 2},

    // --- Hardware panel state (read-only mirror of the surface) ---------------------------
    FieldSpec{.name = "Main Knob", .group = HardwarePanel, .segment = Panel, .byteOffset = 4,
              .codec = FieldCodec::Scalar, .readOnly = true,
              .rawMin = -1000, .rawMax = 0, .valueMin = -100.0, .valueMax = 0.0,
              .unit = AM::ScalarUnit::Decibels},
    FieldSpec{.name = "Phone Knob", .group = HardwarePanel, .segment = Panel, .byteOffset = 8,
              .codec = FieldCodec::Scalar, .readOnly = true,
              .rawMin = -1000, .rawMax = 0, .valueMin = -100.0, .valueMax = 0.0,
              .unit = AM::ScalarUnit::Decibels},
    FieldSpec{.name = "Mix Knob", .group = HardwarePanel, .segment = Panel, .byteOffset = 12,
              .codec = FieldCodec::Scalar, .readOnly = true,
              .rawMin = 0, .rawMax = 1000, .valueMin = 0.0, .valueMax = 100.0,
              .unit = AM::ScalarUnit::Percent},
    FieldSpec{.name = "Reverb Knob", .group = HardwarePanel, .segment = Panel, .byteOffset = 24,
              .codec = FieldCodec::Scalar, .readOnly = true,
              .rawMin = -1000, .rawMax = 0, .valueMin = -100.0, .valueMax = 0.0,
              .unit = AM::ScalarUnit::Decibels},
    // Not in the Linux reference; captured on hardware: the unit's reverb on/off state.
    FieldSpec{.name = "Reverb Active", .group = HardwarePanel, .segment = Panel, .byteOffset = 20,
              .codec = FieldCodec::Bool, .readOnly = true},
    FieldSpec{.name = "FireWire LED", .group = HardwarePanel, .segment = Panel, .byteOffset = 36,
              .codec = FieldCodec::EnumIndex, .readOnly = true, .choices = kFireWireLed},
    // desktop.rs DesktopPanel `panel_button_count`, confirmed on hardware (macOS 12):
    // the first panel quadlet (0x2008) counts presses of the PANEL button, which
    // TC Near answered by showing or hiding its window. A reader compares two
    // values; the first one it sees is only a starting point.
    FieldSpec{.name = "Panel Button Presses", .group = HardwarePanel, .segment = Panel, .byteOffset = 0,
              .codec = FieldCodec::Scalar, .readOnly = true,
              .rawMin = 0, .rawMax = INT32_MAX, .valueMin = 0.0, .valueMax = double(INT32_MAX),
              .unit = AM::ScalarUnit::Generic},
};

// desktop.rs DesktopMeter; -1000..0 in 0.1 dB steps: -100.0..0.0 dB
// (desktopk6_model.rs METER_TLV maps it to -94..0).
inline constexpr std::array kMeters{
    MeterSpec{"Analog In 1", Meters, Meter, 0, -1000, 0, -100.0, 0.0},
    MeterSpec{"Analog In 2", Meters, Meter, 4, -1000, 0, -100.0, 0.0},
    // Not in the Linux reference; captured on hardware: mic level before Boost.
    MeterSpec{"Mic 1 Pre Boost", Meters, Meter, 8, -1000, 0, -100.0, 0.0},
    MeterSpec{"Mixer Out 1", Meters, Meter, 40, -1000, 0, -100.0, 0.0},
    MeterSpec{"Mixer Out 2", Meters, Meter, 44, -1000, 0, -100.0, 0.0},
    MeterSpec{"Stream In 1", Meters, Meter, 48, -1000, 0, -100.0, 0.0},
    MeterSpec{"Stream In 2", Meters, Meter, 52, -1000, 0, -100.0, 0.0},
};

inline constexpr ModelSpec kModel{
    .name = "Desktop Konnekt 6",
    .family = "tc-konnekt",
    .modelId = kModelId,
    .segments = kSegments,
    .groups = kGroups,
    .fields = kFields,
    .meters = kMeters,
};

} // namespace ASFW::Audio::DICE::TCElectronic::Desktop6
