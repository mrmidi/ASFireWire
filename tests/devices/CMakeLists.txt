# tests/devices/CMakeLists.txt

macro(add_device_test TARGET_NAME)
    add_executable(${TARGET_NAME} ${ARGN})
    target_link_libraries(${TARGET_NAME} PRIVATE
        asfw_test_support
        GTest::gtest_main
    )
    gtest_discover_tests(${TARGET_NAME})
endmacro()

# DICE / Focusrite protocol serialization tests
add_device_test(DiceFocusriteSerializationTests
    DiceFocusriteSerializationTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SaffireproCommon.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspTypes.cpp"
)

# Linear DICE bring-up: parity and state tests (ReferencePhase0ParityFixture.inc
# lives in the support dir).
add_device_test(DiceFamilyDriverTests
    DiceFamilyDriverTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
)

# TCD22xx receiver dump through the TCAT firmware-loader PEEK, against a simulated mailbox.
add_device_test(DiceReceiverDumpTests
    DiceReceiverDumpTests.cpp
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
)

# Scripted FF400/FF800 register sequencing, clock admission, and resource ownership.
add_device_test(FirefaceFamilyDriverTests
    FirefaceFamilyDriverTests.cpp
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/RME/FirefaceSettings.cpp"
)

# Scripted Digi 002/003 register sequencing and clock health.
add_device_test(Digi00xFamilyDriverTests
    Digi00xFamilyDriverTests.cpp
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
)

# Digi 002/003 backend/probe selection, protocol object, nub description and profile.
add_device_test(Digi00xWiringTests
    Digi00xWiringTests.cpp
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AudioProfileRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/MOTU/MotuProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MackieOnyx400FProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/GenericAvcProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/ApogeeDuetProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MAudioSpecialProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/DICE/DiceProfile.cpp"
    "${ASFW_DRIVER_DIR}/Midi/Capabilities/MidiEndpointCapabilities.cpp"
)

# Fireface settings flash decode and configuration-register encode (pure, no bus).
add_device_test(FirefaceSettingsTests
    FirefaceSettingsTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/RME/FirefaceSettings.cpp"
)

# Generic audio duplex IRM stream reservations and channel geometry tests
add_device_test(DuplexIRMReservationsTests
    DuplexIRMReservationsTests.cpp
    "${ASFW_DRIVER_DIR}/Bus/IRM/IRMClient.cpp"
)

# Generic DICE / TCAT protocol split tests
add_device_test(DICETcatProtocolTests
    DICETcatProtocolTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/TCAT/DICETcatProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspTypes.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SaffireproCommon.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
)

# TC Electronic Konnekt control provider: live polling against a simulated unit.
add_device_test(TcKonnektProtocolTests
    TcKonnektProtocolTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/TCElectronic/TcKonnektProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Model/Topology/Validate.cpp"
    "${ASFW_DRIVER_DIR}/UserClient/WireFormats/ControlSnapshotDocument.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Controls/CoreAudioProjection.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/TCAT/DICETcatProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
)

# Blocking DICE register access used by the linear bring-up.
add_device_test(DiceDeviceIoTests
    DiceDeviceIoTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
)

# DICE golden wire traces against the simulated device.
# Goldens live in tests/golden/dice; ASFW_UPDATE_GOLDEN=1 rewrites them.
add_device_test(DiceWireCharacterizationTests
    DiceWireCharacterizationTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/TCAT/DICETcatProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspTypes.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SaffireproCommon.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
)

# TCAT router program re-load per rate mode (Saffire family policy).
add_device_test(DiceRouterReloadTests
    DiceRouterReloadTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/TCAT/DICETcatProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
)

# Saffire Pro 24 DSP steps around a clock change (DSP-ready wait, DSP restart).
add_device_test(SPro24DspClockChangeTests
    SPro24DspClockChangeTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/TCAT/DICETcatProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspTypes.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SaffireproCommon.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
)

# Session-layer golden traces of today's duplex coordinator.
# Goldens live in tests/golden/session; ASFW_UPDATE_GOLDEN=1 rewrites them.
add_device_test(SessionCharacterizationTests
    SessionCharacterizationTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Session/AudioSessions.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/RestartRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/SessionScheduler.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/StopRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
    "${ASFW_DRIVER_DIR}/DeviceProfiles/Audio/AudioDeviceCatalog.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioRuntimeRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Bus/IRM/IRMClient.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/TCAT/DICETcatProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspTypes.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SaffireproCommon.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/DiceFamilyAdapter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/AudioDeviceHost.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioNubPublisher.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AudioProfileRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/MOTU/MotuProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MackieOnyx400FProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/GenericAvcProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/ApogeeDuetProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MAudioSpecialProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/DICE/DiceProfile.cpp"
    "${ASFW_DRIVER_DIR}/Midi/Capabilities/MidiEndpointCapabilities.cpp"
)

# Audio stop/start/restart with a MIDI client open: the real session and DICE
# protocol through the coordinator's MIDI run bracket, against a no-MIDI rig.
add_device_test(MidiAudioRestartTests
    MidiAudioRestartTests.cpp
    "${ASFW_DRIVER_DIR}/Midi/Capabilities/MidiEndpointCapabilities.cpp"
    "${ASFW_DRIVER_DIR}/Midi/Ump/MidiByteStreamToUmp.cpp"
    "${ASFW_DRIVER_DIR}/Midi/Ump/UmpToMidiByteStream.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/AudioSessions.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/RestartRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/SessionScheduler.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/StopRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
    "${ASFW_DRIVER_DIR}/DeviceProfiles/Audio/AudioDeviceCatalog.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioRuntimeRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Bus/IRM/IRMClient.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/TCAT/DICETcatProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspTypes.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SaffireproCommon.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/DiceFamilyAdapter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/AudioDeviceHost.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioNubPublisher.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AudioProfileRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/MOTU/MotuProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MackieOnyx400FProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/GenericAvcProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/ApogeeDuetProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MAudioSpecialProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/DICE/DiceProfile.cpp"
)

# Session scheduler: overlapping requests, faults, teardown.
add_device_test(AudioSessionSchedulerTests
    AudioSessionSchedulerTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Session/AudioSessions.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/RestartRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/SessionScheduler.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/StopRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
    "${ASFW_DRIVER_DIR}/DeviceProfiles/Audio/AudioDeviceCatalog.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioRuntimeRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Bus/IRM/IRMClient.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/TCAT/DICETcatProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspTypes.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SaffireproCommon.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/DiceFamilyAdapter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/AudioDeviceHost.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioNubPublisher.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AudioProfileRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/MOTU/MotuProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MackieOnyx400FProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/GenericAvcProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/ApogeeDuetProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MAudioSpecialProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/DICE/DiceProfile.cpp"
    "${ASFW_DRIVER_DIR}/Midi/Capabilities/MidiEndpointCapabilities.cpp"
)

# MOTU on the audio device host over the real session: a bus reset while streaming rebinds.
add_device_test(MotuHostRebindTests
    MotuHostRebindTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Host/AudioDeviceHost.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/MotuFamilyAdapter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/AudioSessions.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/RestartRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/SessionScheduler.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/StopRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
    "${ASFW_DRIVER_DIR}/DeviceProfiles/Audio/AudioDeviceCatalog.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioRuntimeRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Bus/IRM/IRMClient.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/TCAT/DICETcatProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspTypes.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SaffireproCommon.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/DiceFamilyAdapter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioNubPublisher.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AudioProfileRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/MOTU/MotuProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MackieOnyx400FProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/GenericAvcProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/ApogeeDuetProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MAudioSpecialProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/DICE/DiceProfile.cpp"
    "${ASFW_DRIVER_DIR}/Midi/Capabilities/MidiEndpointCapabilities.cpp"
)

# FW-74: resolver-owned duplex stream geometry, wire-format quirks, and host recipe.
add_device_test(DuplexStreamProfileTests
    DuplexStreamProfileTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
    "${ASFW_DRIVER_DIR}/DeviceProfiles/Audio/AudioDeviceCatalog.cpp"
)

# BeBoBProtocol base-class: async ApplyClockConfig chain, timer settle, epoch cancel.
add_device_test(BeBoBProtocolTests
    BeBoBProtocolTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/BeBoB/BeBoBProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/BeBoB/MAudioSpecialProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Protocols/AVC/CMP/CMPClient.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWDevice.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWUnit.cpp"
    "${ASFW_DRIVER_DIR}/Protocols/AVC/FCPTransport.cpp"
)

add_device_test(DiceRuntimeDeviceConfigTests
    DiceRuntimeDeviceConfigTests.cpp
)

# FW-65: sync/async bridge (WaitForAsyncResult) characterization tests (header-only)
add_device_test(WaitForAsyncResultTests
    WaitForAsyncResultTests.cpp
)

# FW-130: Apogee Duet device spec (control caps + CIP quirks), header-only
add_device_test(ApogeeCapsTests
    ApogeeCapsTests.cpp
)

# FW-126: OXFW-common vendor framing template + Apogee code table
add_device_test(OxfwVendorFramingTests
    OxfwVendorFramingTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeVendorCodec.cpp"
)

# FW-129: Duet FCP dispatch and meter register reads
add_device_test(ApogeeTransportTests
    ApogeeTransportTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeTransport.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeVendorCodec.cpp"
    "${ASFW_DRIVER_DIR}/Protocols/AVC/FCPTransport.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWDevice.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWUnit.cpp"
)

# FW-128: Duet params serialization (pure, no transport)
add_device_test(ApogeeParamsSerdesTests
    ApogeeParamsSerdesTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeParamsSerdes.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeVendorCodec.cpp"
)

# FW-128: OXFW-common params cache/diff engine (header-only template)
add_device_test(OxfwParamsEngineTests
    OxfwParamsEngineTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeParamsSerdes.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeVendorCodec.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeTransport.cpp"
    "${ASFW_DRIVER_DIR}/Protocols/AVC/FCPTransport.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWDevice.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWUnit.cpp"
)

# FW-137: Oxford FW970/971 chip-common CSR reads
add_device_test(OxfordCsrTests
    OxfordCsrTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/OxfordCsr.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeDuetProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Model/Topology/Validate.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeDuetDuplex.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeParamsSerdes.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeVendorCodec.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeTransport.cpp"
    "${ASFW_DRIVER_DIR}/Bus/IRM/IRMClient.cpp"
    "${ASFW_DRIVER_DIR}/Protocols/AVC/CMP/CMPClient.cpp"
    "${ASFW_DRIVER_DIR}/Protocols/AVC/FCPTransport.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWDevice.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWUnit.cpp"
)

# FW-139: OXFW two-tier stream-format discovery (reported list vs probed rates)

# FW-138: shared AV/C test rig (deferred bus + real FCPTransport + target responder)
add_device_test(AvcTestRigTests
    AvcTestRigTests.cpp
    "${ASFW_DRIVER_DIR}/Protocols/AVC/FCPTransport.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWDevice.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWUnit.cpp"
)

# Apogee Duet vendor command encoding/decoding tests (previously orphaned)
add_device_test(ApogeeDuetVendorCmdTests
    ApogeeDuetVendorCmdTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeDuetProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Model/Topology/Validate.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeDuetDuplex.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeParamsSerdes.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/OxfordCsr.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeVendorCodec.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeTransport.cpp"
    "${ASFW_DRIVER_DIR}/Bus/IRM/IRMClient.cpp"
    "${ASFW_DRIVER_DIR}/Protocols/AVC/CMP/CMPClient.cpp"
    "${ASFW_DRIVER_DIR}/Protocols/AVC/FCPTransport.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWDevice.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWUnit.cpp"
)

# Apogee Duet clock transition tests
add_device_test(ApogeeDuetClockTransitionTests
    ApogeeDuetClockTransitionTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeDuetProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Model/Topology/Validate.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeDuetDuplex.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeParamsSerdes.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/OxfordCsr.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeVendorCodec.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Oxford/Apogee/ApogeeTransport.cpp"
    "${ASFW_DRIVER_DIR}/Bus/IRM/IRMClient.cpp"
    "${ASFW_DRIVER_DIR}/Protocols/AVC/CMP/CMPClient.cpp"
    "${ASFW_DRIVER_DIR}/Protocols/AVC/FCPTransport.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWDevice.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWUnit.cpp"
)

add_device_test(AVCStartReadinessTests
    AVCStartReadinessTests.cpp
)

# Echo Fireworks (Mackie Onyx 400F): EFC codec + transaction runner.
add_device_test(FireworksEfcTests
    FireworksEfcTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Fireworks/EfcProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Fireworks/EfcTransport.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
)

# FireworksProtocol on the BeBoB base: geometry gate + EFC clock apply.
add_device_test(FireworksProtocolTests
    FireworksProtocolTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Fireworks/EfcProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Fireworks/EfcTransport.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Fireworks/FireworksProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/BeBoB/BeBoBProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Bus/IRM/IRMClient.cpp"
    "${ASFW_DRIVER_DIR}/Protocols/AVC/CMP/CMPClient.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Protocols/AVC/FCPTransport.cpp"
)

# One device catalog: the table that replaces the five independent matchers.
# The Supported-row assertion is the one that would have caught #115.
add_device_test(AudioDeviceCatalogTests
    AudioDeviceCatalogTests.cpp
    "${ASFW_DRIVER_DIR}/DeviceProfiles/Audio/AudioDeviceCatalog.cpp"
)

# The catalog must be shown to agree with the matchers it replaces BEFORE it
# replaces them, or the collapse is a behaviour change wearing a refactor's name.
add_device_test(CatalogMatcherAgreementTests
    CatalogMatcherAgreementTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
)

# The pure half of DeviceProtocolFactory: which protocol an identity selects.
# Create() itself constructs DriverKit objects and only runs on hardware, which
# is why #115 could hide in the decision for as long as it did.
add_device_test(DeviceProtocolChoiceTests
    DeviceProtocolChoiceTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
)

# The catalog's stream traits. Proven against the matchers they replace in
# fa6c48f4, while those were still live.
add_device_test(DeviceStreamTraitsAgreementTests
    DeviceStreamTraitsAgreementTests.cpp
    "${ASFW_DRIVER_DIR}/DeviceProfiles/Audio/AudioDeviceCatalog.cpp"
)

# Audio backend lifecycle and publication race tests (controlled interleavings)
add_device_test(BackendLifecycleRaceTests
    BackendLifecycleRaceTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Host/DiceFamilyAdapter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/AudioDeviceHost.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/AudioSessions.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/RestartRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/SessionScheduler.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/StopRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
    "${ASFW_DRIVER_DIR}/DeviceProfiles/Audio/AudioDeviceCatalog.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioRuntimeRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioNubPublisher.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Bus/IRM/IRMClient.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AudioProfileRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/MOTU/MotuProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MackieOnyx400FProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/GenericAvcProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/ApogeeDuetProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MAudioSpecialProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/DICE/DiceProfile.cpp"
    "${ASFW_DRIVER_DIR}/Midi/Capabilities/MidiEndpointCapabilities.cpp"
)

# Audio device host: the one lifecycle shell over every family.
add_device_test(AudioDeviceHostTests
    AudioDeviceHostTests.cpp
    "${ASFW_DRIVER_DIR}/Midi/Core/MidiEndpointPublication.cpp"
    "${ASFW_DRIVER_DIR}/Midi/Capabilities/MidiEndpointCapabilities.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/AudioDeviceHost.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/AudioSessions.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/RestartRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/SessionScheduler.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/StopRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
    "${ASFW_DRIVER_DIR}/DeviceProfiles/Audio/AudioDeviceCatalog.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioRuntimeRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioNubPublisher.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Bus/IRM/IRMClient.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AudioProfileRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/MOTU/MotuProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MackieOnyx400FProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/GenericAvcProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/ApogeeDuetProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MAudioSpecialProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/DICE/DiceProfile.cpp"
)

# SelectProbeBootstrap mapping tests
add_device_test(SelectProbeBootstrapTests
    SelectProbeBootstrapTests.cpp
    "${ASFW_DRIVER_DIR}/DeviceProfiles/Audio/AudioDeviceCatalog.cpp"
)

# Config ROM unit evidence -> catalog plan -> AV/C probe decision
add_device_test(AvcProbeAdmissionTests
    AvcProbeAdmissionTests.cpp
    "${ASFW_DRIVER_DIR}/DeviceProfiles/Audio/AudioDeviceCatalog.cpp"
)

# BeBoB capture channel map tests
add_device_test(BeBoBCaptureChannelMapTests
    BeBoBCaptureChannelMapTests.cpp
)

# M-Audio special firmware capture channel order and model-specific skew
add_device_test(MAudioCaptureChannelMapTests
    MAudioCaptureChannelMapTests.cpp
)

# M-Audio 48 kHz internal-clock TX cadence and commit policy.
add_device_test(MAudioInternalTxTimingTests
    MAudioInternalTxTimingTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/BeBoB/MAudioInternalTxTiming.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Wire/AMDTP/AmdtpCadence.cpp"
)

add_device_test(MAudioTxClockBridgeTests
    MAudioTxClockBridgeTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Families/BeBoB/MAudio/MAudioTxClockBridge.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Families/BeBoB/MAudio/MAudioPresentationObserver.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Families/BeBoB/MAudio/MAudioDuplexChoreography.cpp"
)

# The generic DICE identity rule, the catalog fallback it drives, and the
# section-table bounds checked before the first write to an unknown unit.
add_device_test(DiceIdentityTests
    DiceIdentityTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
)

add_device_test(DiceMultirateClockTests
    DiceMultirateClockTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp")
target_compile_definitions(DiceMultirateClockTests PRIVATE ASFW_DICE_MULTIRATE_VALIDATION=1)

# Rates of a DICE without EAP: announced from CLOCK_CAPS, layout read after the
# switch. The flag matches every Xcode build.
add_device_test(DiceNonEapRateTests
    DiceNonEapRateTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/TCAT/DICETcatProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp")
target_compile_definitions(DiceNonEapRateTests PRIVATE ASFW_DICE_MULTIRATE_VALIDATION=1)

# RME Fireface adapter on the audio device host.
add_device_test(RmeFamilyAdapterTests
    RmeFamilyAdapterTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Host/RmeFamilyAdapter.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWDevice.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWUnit.cpp"
)

# MOTU adapter on the audio device host. Runs the real
# MotuProtocol over a recording bus.
add_device_test(MotuFamilyAdapterTests
    MotuFamilyAdapterTests.cpp
    "${ASFW_DRIVER_DIR}/Midi/Capabilities/MidiEndpointCapabilities.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/MotuFamilyAdapter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/MOTU/MotuProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
    "${ASFW_DRIVER_DIR}/DeviceProfiles/Audio/AudioDeviceCatalog.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWDevice.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWUnit.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioRuntimeRegistry.cpp"
)

# AV/C adapter on the audio device host.
add_device_test(AvcFamilyAdapterTests
    AvcFamilyAdapterTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Host/AvcFamilyAdapter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWDevice.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWUnit.cpp"
)

# AudioCoordinator routing: every family to the audio device host.
# Links the coordinator and the host with the real
# isoch transport; only the device manager is faked.
add_device_test(AudioCoordinatorRoutingTests
    AudioCoordinatorRoutingTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioCoordinator.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioRuntimeRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioNubPublisher.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/AudioDeviceHost.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/RmeFamilyAdapter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/AvcFamilyAdapter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/MotuFamilyAdapter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/MOTU/MotuProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/AudioSessions.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/RestartRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/SessionScheduler.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/StopRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
    "${ASFW_DRIVER_DIR}/DeviceProfiles/Audio/AudioDeviceCatalog.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/DiceFamilyAdapter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Backends/IsochDuplexHostTransport.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/TCAT/DICETcatProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspTypes.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SaffireproCommon.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWDevice.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWUnit.cpp"
    "${ASFW_DRIVER_DIR}/Bus/IRM/IRMClient.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AudioProfileRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/MOTU/MotuProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MackieOnyx400FProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/GenericAvcProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/ApogeeDuetProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MAudioSpecialProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/DICE/DiceProfile.cpp"
    "${ASFW_DRIVER_DIR}/Isoch/IsochService.cpp"
    "${ASFW_DRIVER_DIR}/Isoch/Transmit/IsochTransmitContext.cpp"
    "${ASFW_DRIVER_DIR}/Isoch/Transmit/IsochTxDmaRing.cpp"
    "${ASFW_DRIVER_DIR}/Isoch/Transmit/IsochTxDescriptorSlab.cpp"
    "${ASFW_DRIVER_DIR}/Isoch/Receive/IsochReceiveContext.cpp"
    "${ASFW_DRIVER_DIR}/Isoch/Receive/IsochRxDmaRing.cpp"
    "${ASFW_DRIVER_DIR}/Isoch/Memory/IsochDMAMemoryManager.cpp"
    "${ASFW_DRIVER_DIR}/Shared/Memory/DMAMemoryManager.cpp"
    "${ASFW_DRIVER_DIR}/Shared/Rings/DescriptorRing.cpp"
    "${ASFW_DRIVER_DIR}/Shared/Rings/BufferRing.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Engine/Direct/AudioClockPublisher.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Engine/Direct/DirectInputWriter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Engine/Direct/Rx/RxAudioPacketProcessor.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Engine/Direct/Rx/DirectAudioReceiveConsumer.cpp"
    "${ASFW_DRIVER_DIR}/Common/BarrierUtils.cpp"
    "${ASFW_DRIVER_DIR}/Midi/Capabilities/MidiEndpointCapabilities.cpp"
)

# DICE family adapter on the audio device host: Describe refusals, runtime-fault
# judgement, and device-event mapping.
add_device_test(DiceFamilyAdapterTests
    DiceFamilyAdapterTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Session/AudioSessions.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/RestartRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/SessionScheduler.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Session/StopRoutine.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DeviceProtocolChoice.cpp"
    "${ASFW_DRIVER_DIR}/DeviceProfiles/Audio/AudioDeviceCatalog.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioRuntimeRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Bus/IRM/IRMClient.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DICETransaction.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceDeviceIo.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceNotificationRouter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Core/DiceFamilyDriver.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/TCAT/DICETcatProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SPro24DspTypes.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/DICE/Focusrite/SaffireproCommon.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/DiceFamilyAdapter.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Host/AudioDeviceHost.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Core/AudioNubPublisher.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AudioProfileRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/MOTU/MotuProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MackieOnyx400FProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/GenericAvcProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/ApogeeDuetProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/AVC/MAudioSpecialProfile.cpp"
    "${ASFW_DRIVER_DIR}/Audio/DriverKit/Config/DICE/DiceProfile.cpp"
    "${ASFW_DRIVER_DIR}/Midi/Capabilities/MidiEndpointCapabilities.cpp"
)

# Prism Sound Orpheus protocol and control provider tests
add_device_test(OrpheusProtocolTests
    OrpheusProtocolTests.cpp
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Prism/Orpheus/OrpheusVendorCodec.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/Prism/Orpheus/OrpheusProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Model/Topology/Validate.cpp"
    "${ASFW_DRIVER_DIR}/Audio/Protocols/BeBoB/BeBoBProtocol.cpp"
    "${ASFW_DRIVER_DIR}/Protocols/AVC/CMP/CMPClient.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/DeviceRegistry.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWDevice.cpp"
    "${ASFW_DRIVER_DIR}/Discovery/FWUnit.cpp"
    "${ASFW_DRIVER_DIR}/Protocols/AVC/FCPTransport.cpp"
)

