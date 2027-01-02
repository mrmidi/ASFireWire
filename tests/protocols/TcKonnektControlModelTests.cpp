// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2027 ASFireWire Project
//
// Desktop Konnekt 6 control table against the Linux register layout
// (snd-firewire-ctl-services protocols/dice/src/tcelectronic/desktop.rs).

#include <gtest/gtest.h>
#include "ASFWDriver/Audio/Model/Topology/Validate.hpp"
#include "ASFWDriver/Audio/Protocols/DICE/TCElectronic/TcKonnektControlModel.hpp"
#include "ASFWDriver/Audio/Protocols/DICE/TCElectronic/TcKonnektDesktop6.hpp"

#include <cmath>
#include <cstring>

using namespace ASFW::Audio::DICE::TCElectronic;
namespace AM = ASFW::AudioModel;
namespace K6 = ASFW::Audio::DICE::TCElectronic::Desktop6;

namespace {

size_t FieldNamed(const char* name) {
    for (size_t i = 0; i < K6::kModel.fields.size(); ++i) {
        if (std::strcmp(K6::kModel.fields[i].name, name) == 0) return i;
    }
    ADD_FAILURE() << "no field " << name;
    return 0;
}

AM::ParameterId Id(const char* name) { return ParameterIdFor(FieldNamed(name)); }

void Put(SegmentImages& images, uint8_t segment, uint32_t offset, int32_t value) {
    StoreBE32(images[segment], offset, static_cast<uint32_t>(value));
}

SegmentImages SampleImages() {
    auto images = MakeEmptyImages(K6::kModel);
    Put(images, K6::HwState, 0, 2);        // meter target: Post
    Put(images, K6::HwState, 4, 0);        // mono off
    Put(images, K6::HwState, 8, 1);        // knob assigned to headphones
    Put(images, K6::HwState, 12, 1);       // dim on
    Put(images, K6::HwState, 16, -500);    // dim level
    Put(images, K6::HwState, 20, 0);       // scene: Mic + Inst
    Put(images, K6::HwState, 28, 0x2);     // reverb to phones only
    Put(images, K6::HwState, 32, 1);       // backlight
    Put(images, K6::HwState, 52, 1);       // 48V
    Put(images, K6::HwState, 56, 0);       // boost off
    Put(images, K6::Config, 4, 2);         // stand-alone 48 kHz
    Put(images, K6::Mixer, 12, -1000);     // mic 1 level
    Put(images, K6::Mixer, 16, -25);       // mic 1 pan
    Put(images, K6::Mixer, 20, 0);         // mic 1 send
    Put(images, K6::Mixer, 648, 0x05);     // headphones from DAW 3/4
    Put(images, K6::Panel, 12, 500);       // mix knob half way
    Put(images, K6::Meter, 0, -94);        // analog in 1 meter
    return images;
}

} // namespace

TEST(TcKonnektDesktop6, SegmentLayoutMatchesLinuxReference) {
    ASSERT_EQ(K6::kSegments.size(), 5U);
    EXPECT_EQ(K6::kSegments[K6::HwState].offset, 0x0008U);
    EXPECT_EQ(K6::kSegments[K6::HwState].size, 144U);
    EXPECT_EQ(K6::kSegments[K6::Config].offset, 0x0098U);
    EXPECT_EQ(K6::kSegments[K6::Mixer].offset, 0x00b8U);
    EXPECT_EQ(K6::kSegments[K6::Mixer].size, 688U);
    EXPECT_EQ(K6::kSegments[K6::Panel].offset, 0x2008U);
    EXPECT_EQ(K6::kSegments[K6::Meter].offset, 0x20e4U);
    EXPECT_EQ(K6::kSegments[K6::Meter].size, 92U);
    for (const auto& f : K6::kFields) {
        EXPECT_LE(f.byteOffset + 4u, K6::kSegments[f.segment].size) << f.name;
        EXPECT_LT(f.group, K6::kGroups.size()) << f.name;
    }
}

TEST(TcKonnektDesktop6, SnapshotIsValidAndDecodesValues) {
    const auto images = SampleImages();
    const auto snap = BuildKonnektControls(K6::kModel, images, 7, 3);

    ASSERT_TRUE(AM::validate(snap.topology)) << AM::validate(snap.topology).error().message;
    const auto state = AM::validateState(snap.topology, snap.state);
    ASSERT_TRUE(state) << state.error().message;
    EXPECT_EQ(snap.family, "tc-konnekt");
    EXPECT_EQ(snap.topology.nodes.size(), K6::kGroups.size());

    const auto& p = snap.state.parameters;
    EXPECT_EQ(std::get<int64_t>(p.at(Id("Meter Source")).value), 2);
    EXPECT_EQ(std::get<int64_t>(p.at(Id("Scene")).value), 0);
    EXPECT_TRUE(std::get<bool>(p.at(Id("Speaker Dim")).value));
    EXPECT_TRUE(std::get<bool>(p.at(Id("Big Knob Controls Headphones")).value));
    EXPECT_FALSE(std::get<bool>(p.at(Id("Reverb To Main Output")).value));
    EXPECT_TRUE(std::get<bool>(p.at(Id("Reverb To Phones Output")).value));
    EXPECT_TRUE(std::get<bool>(p.at(Id("Mic 1 48V")).value));
    EXPECT_EQ(std::get<int64_t>(p.at(Id("Headphone Source")).value), 0x05);
    EXPECT_EQ(std::get<int64_t>(p.at(Id("Stand Alone Sample Rate")).value), 2);
    EXPECT_DOUBLE_EQ(std::get<double>(p.at(Id("Mic 1 Level")).value), -100.0);
    EXPECT_DOUBLE_EQ(std::get<double>(p.at(Id("Mic 1 Send")).value), 0.0);
    EXPECT_DOUBLE_EQ(std::get<double>(p.at(Id("Mic 1 Pan")).value), -25.0);
    EXPECT_DOUBLE_EQ(std::get<double>(p.at(Id("Mix Knob")).value), 50.0);
    // Levels are in 0.1 dB steps (TC Near shows -40 dB for raw -404).
    EXPECT_NEAR(std::get<double>(p.at(Id("Speaker Dim Level")).value), -50.0, 1e-9);
    EXPECT_NEAR(snap.state.meters.at(AM::MeterId{kKonnektMeterBase}), -9.4, 1e-9);
}

TEST(TcKonnektDesktop6, ReverbActiveIsAReadOnlyFlagAtTheCapturedAddress) {
    auto images = SampleImages();
    const auto& f = K6::kModel.fields[FieldNamed("Reverb Active")];
    EXPECT_EQ(K6::kSegments[f.segment].offset + f.byteOffset, 0x201cU);
    EXPECT_FALSE(std::get<bool>(DecodeField(f, images)));
    Put(images, K6::Panel, 20, 1);
    EXPECT_TRUE(std::get<bool>(DecodeField(f, images)));
    EXPECT_FALSE(BuildKonnektWrite(K6::kModel, images, Id("Reverb Active"), false));
}

TEST(TcKonnektDesktop6, PanelButtonPressesIsAReadOnlyCountAtTheCapturedAddress) {
    auto images = SampleImages();
    const auto& f = K6::kModel.fields[FieldNamed("Panel Button Presses")];
    EXPECT_EQ(K6::kSegments[f.segment].offset + f.byteOffset, 0x2008U);
    Put(images, K6::Panel, 0, 0);
    EXPECT_DOUBLE_EQ(std::get<double>(DecodeField(f, images)), 0.0);
    Put(images, K6::Panel, 0, 17);
    EXPECT_DOUBLE_EQ(std::get<double>(DecodeField(f, images)), 17.0);
    Put(images, K6::Panel, 0, 123456);
    EXPECT_DOUBLE_EQ(std::get<double>(DecodeField(f, images)), 123456.0);
    EXPECT_FALSE(BuildKonnektWrite(K6::kModel, images, Id("Panel Button Presses"), 18.0));
}

TEST(TcKonnektDesktop6, LiveControlsAreTheSurfaceTheHardwareStateAndTheMeters) {
    EXPECT_EQ(LiveSegments(K6::kModel), (std::vector<uint8_t>{K6::HwState, K6::Panel, K6::Meter}));
    ASFW::Audio::Controls::LiveControls live;
    DecodeLiveControls(K6::kModel, SampleImages(), live);
    const auto has = [&](const char* name) {
        return std::ranges::contains(live.parameters, Id(name), [](const auto& entry) { return entry.first; });
    };
    EXPECT_TRUE(has("Scene"));
    EXPECT_TRUE(has("Main Knob"));
    EXPECT_TRUE(has("Reverb Active"));
    EXPECT_TRUE(has("Panel Button Presses"));
    EXPECT_FALSE(has("Mic 1 Level"));
    EXPECT_FALSE(has("Stand Alone Sample Rate"));
    ASSERT_EQ(live.meters.size(), K6::kMeters.size());
    EXPECT_NEAR(live.meters[0].second, -9.4, 1e-9);
}

// Offsets captured on a Desktop Konnekt 6 (firmware 2.02) with TC Near and
// konnekt-probe snapshot/diff. They differ from snd-firewire-ctl-services.
TEST(TcKonnektDesktop6, DualInstOffsetsMatchHardwareCapture) {
    struct Case { const char* name; uint32_t diceOffset; };
    const Case cases[] = {
        {"Inst 1 Level", 0x00a0119c},
        {"Inst 1 Pan", 0x00a011a0},
        {"Inst 1 Send", 0x00a011a4},
        {"Inst 2 Level (Inst + Inst)", 0x00a011ac},
        {"Inst 2 Pan (Inst + Inst)", 0x00a011b0},
        {"Inst 2 Send (Inst + Inst)", 0x00a011b4},
    };
    auto images = SampleImages();
    Put(images, K6::HwState, 20, 1);       // scene: Inst + Inst
    for (const auto& c : cases) {
        const auto write = BuildKonnektWrite(K6::kModel, images, Id(c.name), AM::ParameterValue{-40.4});
        ASSERT_TRUE(write.has_value()) << c.name;
        ASSERT_EQ(write->quadlets.size(), 1U) << c.name;
        EXPECT_EQ(write->quadlets[0].diceOffset, c.diceOffset) << c.name;
    }
}

TEST(TcKonnektDesktop6, MicInstSecondSendMatchesHardwareCapture) {
    auto images = SampleImages();
    Put(images, K6::HwState, 20, 0);       // scene: Mic + Inst
    const auto write = BuildKonnektWrite(K6::kModel, images, Id("Inst 2 Send"), AM::ParameterValue{-40.4});
    ASSERT_TRUE(write.has_value());
    ASSERT_EQ(write->quadlets.size(), 1U);
    EXPECT_EQ(write->quadlets[0].diceOffset, 0x00a010dcU);
}

TEST(TcKonnektDesktop6, SceneDecidesWhichStripControlsApply) {
    auto images = SampleImages();
    auto snap = BuildKonnektControls(K6::kModel, images, 1, 0);
    EXPECT_TRUE(snap.state.parameters.at(Id("Mic 1 Level")).applicable);
    EXPECT_TRUE(snap.state.parameters.at(Id("Mic 1 48V")).applicable);
    EXPECT_FALSE(snap.state.parameters.at(Id("Inst 1 Level")).applicable);
    EXPECT_FALSE(snap.state.parameters.at(Id("Stereo In Level")).applicable);

    Put(images, K6::HwState, 20, 2); // Stereo In
    snap = BuildKonnektControls(K6::kModel, images, 1, 0);
    EXPECT_FALSE(snap.state.parameters.at(Id("Mic 1 Level")).applicable);
    EXPECT_FALSE(snap.state.parameters.at(Id("Mic 1 48V")).applicable);
    EXPECT_TRUE(snap.state.parameters.at(Id("Stereo In Balance")).applicable);
}

TEST(TcKonnektDesktop6, LevelWriteProducesOneQuadletAtTheLinuxAddress) {
    const auto images = SampleImages();
    const auto write = BuildKonnektWrite(K6::kModel, images, Id("Mic 1 Level"), -50.0);
    ASSERT_TRUE(write);
    ASSERT_EQ(write->quadlets.size(), 1U);
    // BASE_OFFSET + mixer segment + mic_inst_level[0] byte offset.
    EXPECT_EQ(write->quadlets[0].diceOffset, 0x00a01000U + 0x00b8U + 12U);
    EXPECT_EQ(static_cast<int32_t>(write->quadlets[0].value), -500);
    EXPECT_EQ(static_cast<int32_t>(LoadBE32(write->image, 12)), -500);
}

TEST(TcKonnektDesktop6, BitFlagWriteKeepsTheOtherBit) {
    const auto images = SampleImages(); // 0x2: phones on, main off
    const auto write = BuildKonnektWrite(K6::kModel, images, Id("Reverb To Main Output"), true);
    ASSERT_TRUE(write);
    ASSERT_EQ(write->quadlets.size(), 1U);
    EXPECT_EQ(write->quadlets[0].diceOffset, 0x00a01000U + 0x0008U + 28U);
    EXPECT_EQ(write->quadlets[0].value, 0x3U);
}

TEST(TcKonnektDesktop6, EnumWritesUseTheDeviceEncoding) {
    const auto images = SampleImages();
    const auto scene = BuildKonnektWrite(K6::kModel, images, Id("Scene"), int64_t{1});
    ASSERT_TRUE(scene);
    ASSERT_EQ(scene->quadlets.size(), 1U);
    EXPECT_EQ(scene->quadlets[0].value, 1U); // index of Inst + Inst

    const auto hp = BuildKonnektWrite(K6::kModel, images, Id("Headphone Source"), int64_t{0x0b});
    ASSERT_TRUE(hp);
    ASSERT_EQ(hp->quadlets.size(), 1U);
    EXPECT_EQ(hp->quadlets[0].diceOffset, 0x00a01000U + 0x00b8U + 648U);
    EXPECT_EQ(hp->quadlets[0].value, 0x0bU);

    const auto rate = BuildKonnektWrite(K6::kModel, images, Id("Stand Alone Sample Rate"), int64_t{4});
    ASSERT_TRUE(rate);
    EXPECT_EQ(rate->quadlets.at(0).diceOffset, 0x00a01000U + 0x0098U + 4U);
    EXPECT_EQ(rate->quadlets.at(0).value, 4U);
}

TEST(TcKonnektDesktop6, RefusesBadWrites) {
    const auto images = SampleImages();
    EXPECT_FALSE(BuildKonnektWrite(K6::kModel, images, Id("Main Knob"), -10.0));      // read-only
    EXPECT_FALSE(BuildKonnektWrite(K6::kModel, images, Id("Scene"), int64_t{7}));     // not offered
    EXPECT_FALSE(BuildKonnektWrite(K6::kModel, images, Id("Speaker Dim"), 1.0));      // wrong type
    EXPECT_FALSE(BuildKonnektWrite(K6::kModel, images, AM::ParameterId{1}, true));    // unknown id
    const auto same = BuildKonnektWrite(K6::kModel, images, Id("Speaker Dim"), true);  // no change
    ASSERT_TRUE(same);
    EXPECT_TRUE(same->quadlets.empty());
}

TEST(TcKonnektDesktop6, ScalarWritesClampToTheDeviceRange) {
    const auto images = SampleImages();
    const auto dim = BuildKonnektWrite(K6::kModel, images, Id("Speaker Dim Level"), 0.0);
    ASSERT_TRUE(dim);
    EXPECT_EQ(static_cast<int32_t>(dim->quadlets.at(0).value), -60);
}

TEST(TcKonnektDesktop6, MixerSegmentIsReadInTwoFrames) {
    const auto reads = SegmentReads(K6::kSegments[K6::Mixer]);
    ASSERT_EQ(reads.size(), 2U);
    EXPECT_EQ(reads[0].diceOffset, 0x00a01000U + 0x00b8U);
    EXPECT_EQ(reads[0].size, 512U);
    EXPECT_EQ(reads[1].diceOffset, 0x00a01000U + 0x00b8U + 512U);
    EXPECT_EQ(reads[1].imageOffset, 512U);
    EXPECT_EQ(reads[1].size, 176U);
}

TEST(TcKonnektDesktop6, NotificationSelectsSegments) {
    const auto segments = NotifiedSegments(K6::kModel, 0x00050000);
    ASSERT_EQ(segments.size(), 2U);
    EXPECT_EQ(segments[0], K6::HwState);
    EXPECT_EQ(segments[1], K6::Mixer);
}
