//
//  ASFWDriverUserClient.cpp
//  ASFWDriver
//
//  User client for GUI application communication
//  Refactored into handler-based architecture for maintainability
//

#include "../../Audio/Controls/ControlNotifications.hpp"
#include "ASFWDriverUserClient.h"
#include "../../Audio/Controls/AvcControlChange.hpp"
#include "../../Logging/LogConfig.hpp"
#include "../../Logging/Logging.hpp"
#include "../../Shared/DriverVersionInfo.hpp"
#include "../../Version/DriverVersion.hpp"
#include "ASFWDriver.h"
#include "UserClientRuntimeState.hpp"

#include <DriverKit/IOLib.h>
#include <DriverKit/OSData.h>
#include <memory>
#include <optional>

// Method selectors for ExternalMethod (matching .iig definitions)
enum {
    kMethodGetBusResetCount = 0,
    kMethodGetBusResetHistory = 1,
    kMethodGetControllerStatus = 2,
    // 3 (kMethodGetMetricsSnapshot) retired: it only ever returned
    // kIOReturnUnsupported (FW-171).
    kMethodClearHistory = 4,
    kMethodGetSelfIDCapture = 5,
    // 6 (kMethodGetTopologySnapshot) retired: topology now served via the
    // diagnostics ABI (kMethodDiagGetTopology / ASFWDiagTopology).
    // Selector 7 retired (GUI health check).
    kMethodAsyncRead = 8,
    kMethodAsyncWrite = 9,
    kMethodRegisterStatusListener = 10,
    kMethodCopyStatusSnapshot = 11,
    kMethodGetTransactionResult = 12,
    kMethodRegisterTransactionListener = 13,
    kMethodExportConfigROM = 14,
    kMethodTriggerROMRead = 15,
    kMethodGetDiscoveredDevices = 16,
    kMethodAsyncCompareSwap = 17,
    kMethodGetDriverVersion = 18,
    kMethodSetAsyncVerbosity = 19,
    kMethodSetHexDumps = 20,
    kMethodGetLogConfig = 21,
    kMethodGetAVCUnits = 22,
    kMethodGetSubunitCapabilities = 23,
    kMethodGetSubunitDescriptor = 24,
    kMethodReScanAVCUnits = 25,
    kMethodSendRawFCPCommand = 38,
    kMethodGetRawFCPCommandResult = 39,
    kMethodSetIsochVerbosity = 40,
    // 41 retired (was the dev TX-verifier toggle)
    kMethodSetAudioAutoStart = 42,
    kMethodGetAudioAutoStart = 43,
    kMethodAsyncBlockRead = 44,
    kMethodAsyncBlockWrite = 45,
    // SBP2 address space management
    kMethodAllocateAddressRange = 46,
    kMethodDeallocateAddressRange = 47,
    kMethodReadIncomingData = 48,
    kMethodWriteLocalData = 49,
    kMethodCreateSBP2Session = 52,
    kMethodStartSBP2Login = 53,
    kMethodGetSBP2SessionState = 54,
    kMethodSubmitSBP2Inquiry = 55,
    kMethodGetSBP2InquiryResult = 56,
    kMethodSubmitSBP2Command = 57,
    kMethodGetSBP2CommandResult = 58,
    kMethodSubmitSBP2TaskManagement = 59,
    kMethodReleaseSBP2Session = 60,
    kMethodRequestUserBusReset = 61,
    kMethodStartAudioStreaming = 62,
    kMethodStopAudioStreaming = 63,
    kMethodMotuCapture = 64,
    kMethodGetFCPExchangeLog = 65,
    // 66/67: the analyzer's observer. 65 belongs to the FCP exchange log (#165).
    kMethodSelectAudioObserver = 66,
    kMethodGetAudioObserverState = 67,
    kMethodGetAVCDiscoveryDocument = 68,
    // Device controls (FW-206): topology + state document, async confirmed writes.
    kMethodGetControlSnapshot = 80,
    kMethodSetControlParameter = 81,
    kMethodGetControlWriteResult = 82,
    kMethodSetControlRoute = 83,
    kMethodGetControlLive = 84,
    // TODO(ASFW-IRM): Remove temporary IRM test method after dedicated validation tooling exists.
    kMethodTestIRMAllocation = 26,
    kMethodTestIRMRelease = 27,
    // TODO(ASFW-CMP): Remove temporary CMP test methods after dedicated validation tooling exists.
    kMethodTestCMPConnectOPCR = 28,
    kMethodTestCMPDisconnectOPCR = 29,
    kMethodTestCMPConnectIPCR = 30,
    kMethodTestCMPDisconnectIPCR = 31,

    // Isoch Stream Control
    kMethodStartIsochReceive = 32,
    kMethodStopIsochReceive = 33,

    // 34/35 (kMethodGetIsochRxMetrics / kMethodResetIsochRxMetrics) retired:
    // they returned a zeroed snapshot and a no-op; audio receive health is
    // served by kMethodDiagGetAudioTelemetry (FW-171).

    // Isoch Transmit Control (IT DMA allocation only - no CMP)
    kMethodStartIsochTransmit = 36,
    kMethodStopIsochTransmit = 37,

    // DV capture (raw DIF stream via shared ring, memory type 1)
    kMethodStartDVCapture = 50,
    kMethodStopDVCapture = 51,
};

namespace {

using MethodDispatchResult = std::optional<kern_return_t>;

std::optional<uint32_t> GetFirstScalarInput(const IOUserClientMethodArguments* arguments) {
    if (!arguments || !arguments->scalarInput || arguments->scalarInputCount < 1) {
        return std::nullopt;
    }

    return static_cast<uint32_t>(arguments->scalarInput[0]);
}

MethodDispatchResult DispatchBusResetMethods(ASFW::UserClient::UserClientRuntimeState& runtimeState,
                                             IOUserClientMethodArguments* arguments,
                                             uint64_t selector) {
    switch (selector) {
    case kMethodGetBusResetCount:
        return runtimeState.BusReset().GetBusResetCount(arguments);
    case kMethodGetBusResetHistory:
        return runtimeState.BusReset().GetBusResetHistory(arguments);
    case kMethodClearHistory:
        return runtimeState.BusReset().ClearHistory(arguments);
    case kMethodRequestUserBusReset:
        return runtimeState.BusReset().RequestUserReset(arguments);
    default:
        return std::nullopt;
    }
}

MethodDispatchResult DispatchTopologyMethods(ASFW::UserClient::UserClientRuntimeState& runtimeState,
                                             IOUserClientMethodArguments* arguments,
                                             uint64_t selector) {
    switch (selector) {
    case kMethodGetSelfIDCapture:
        return runtimeState.Topology().GetSelfIDCapture(arguments);
    // kMethodGetTopologySnapshot (6) retired: topology now served via the
    // diagnostics ABI (kMethodDiagGetTopology / ASFWDiagTopology).
    default:
        return std::nullopt;
    }
}

MethodDispatchResult DispatchStatusMethods(ASFW::UserClient::UserClientRuntimeState& runtimeState,
                                           ASFWDriverUserClient& userClient,
                                           IOUserClientMethodArguments* arguments,
                                           uint64_t selector) {
    switch (selector) {
    case kMethodGetControllerStatus:
        return runtimeState.Status().GetControllerStatus(arguments);
    case kMethodRegisterStatusListener:
        return runtimeState.Status().RegisterStatusListener(arguments, &userClient);
    case kMethodCopyStatusSnapshot:
        return runtimeState.Status().CopyStatusSnapshot(arguments);
    default:
        return std::nullopt;
    }
}

MethodDispatchResult DispatchTransactionMethods(
    ASFW::UserClient::UserClientRuntimeState& runtimeState, ASFWDriverUserClient& userClient,
    IOUserClientMethodArguments* arguments, uint64_t selector) {
    switch (selector) {
    case kMethodAsyncRead:
        return runtimeState.Transactions().AsyncRead(arguments, &userClient);
    case kMethodAsyncWrite:
        return runtimeState.Transactions().AsyncWrite(arguments, &userClient);
    case kMethodAsyncBlockRead:
        return runtimeState.Transactions().AsyncBlockRead(arguments, &userClient);
    case kMethodAsyncBlockWrite:
        return runtimeState.Transactions().AsyncBlockWrite(arguments, &userClient);
    case kMethodGetTransactionResult:
        return runtimeState.Transactions().GetTransactionResult(arguments);
    case kMethodRegisterTransactionListener:
        return runtimeState.Transactions().RegisterTransactionListener(arguments, &userClient);
    case kMethodAsyncCompareSwap:
        return runtimeState.Transactions().AsyncCompareSwap(arguments, &userClient);
    default:
        return std::nullopt;
    }
}

MethodDispatchResult DispatchConfigRomMethods(
    ASFW::UserClient::UserClientRuntimeState& runtimeState, IOUserClientMethodArguments* arguments,
    uint64_t selector) {
    switch (selector) {
    case kMethodExportConfigROM:
        return runtimeState.ConfigROM().ExportConfigROM(arguments);
    case kMethodTriggerROMRead:
        return runtimeState.ConfigROM().TriggerROMRead(arguments);
    case kMethodGetDiscoveredDevices:
        return runtimeState.DeviceDiscovery().GetDiscoveredDevices(arguments);
    default:
        return std::nullopt;
    }
}

MethodDispatchResult DispatchAVCMethods(ASFW::UserClient::UserClientRuntimeState& runtimeState,
                                        IOUserClientMethodArguments* arguments,
                                        uint64_t selector) {
    switch (selector) {
    case kMethodGetAVCUnits:
        return runtimeState.AVC().GetAVCUnits(arguments);
    case kMethodGetSubunitCapabilities:
        return runtimeState.AVC().GetSubunitCapabilities(arguments);
    case kMethodGetSubunitDescriptor:
        return runtimeState.AVC().GetSubunitDescriptor(arguments);
    case kMethodReScanAVCUnits:
        return runtimeState.AVC().ReScanAVCUnits(arguments);
    case kMethodSendRawFCPCommand:
        return runtimeState.AVC().SendRawFCPCommand(arguments);
    case kMethodGetRawFCPCommandResult:
        return runtimeState.AVC().GetRawFCPCommandResult(arguments);
    case kMethodGetFCPExchangeLog:
        return runtimeState.AVC().GetFCPExchangeLog(arguments);
    case kMethodGetAVCDiscoveryDocument:
        return runtimeState.AVC().GetAVCDiscoveryDocument(arguments);
    case kMethodGetControlSnapshot:
        return runtimeState.Controls().GetControlSnapshot(arguments);
    case kMethodGetControlLive:
        return runtimeState.Controls().GetControlLive(arguments);
    case kMethodSetControlParameter:
        return runtimeState.Controls().SetControlParameter(arguments);
    case kMethodSetControlRoute:
        return runtimeState.Controls().SetControlRoute(arguments);
    case kMethodGetControlWriteResult:
        return runtimeState.Controls().GetControlWriteResult(arguments);
    default:
        return std::nullopt;
    }
}

kern_return_t HandleGetDriverVersion(IOUserClientMethodArguments* arguments) {
    ASFW_LOG_V3(UserClient, "GetDriverVersion called");
    ASFW_LOG_V3(UserClient, "  structureOutput=%p", arguments->structureOutput);
    ASFW_LOG_V3(UserClient, "  structureOutputDescriptor=%p",
                arguments->structureOutputDescriptor);

    const ASFW::Shared::DriverVersionInfo versionInfo =
        ASFW::Shared::DriverVersionInfo::Create(ASFW::Version::kSemanticVersion,
                                                ASFW::Version::kGitCommitShort,
                                                ASFW::Version::kGitCommitFull,
                                                ASFW::Version::kGitBranch,
                                                ASFW::Version::kBuildTimestamp,
                                                ASFW::Version::kBuildHost,
                                                ASFW::Version::kGitDirty);

    ASFW_LOG_V3(UserClient, "  Creating OSData with %zu bytes", sizeof(versionInfo));

    OSData* data = OSData::withBytes(&versionInfo, sizeof(versionInfo));
    if (!data) {
        ASFW_LOG_V0(UserClient, "  OSData::withBytes failed!");
        return kIOReturnNoMemory;
    }

    arguments->structureOutput = data;
    ASFW_LOG_V3(UserClient, "GetDriverVersion: %{public}s", ASFW::Version::kFullVersionString);
    return kIOReturnSuccess;
}

MethodDispatchResult DispatchDriverScalarSetters(ASFWDriver& driver,
                                                 IOUserClientMethodArguments* arguments,
                                                 uint64_t selector) {
    const auto value = GetFirstScalarInput(arguments);
    switch (selector) {
    case kMethodSetAsyncVerbosity:
        return value ? MethodDispatchResult{driver.SetAsyncVerbosity(*value)}
                     : MethodDispatchResult{kIOReturnBadArgument};
    case kMethodSetIsochVerbosity:
        return value ? MethodDispatchResult{driver.SetIsochVerbosity(*value)}
                     : MethodDispatchResult{kIOReturnBadArgument};
    case kMethodSetHexDumps:
        return value ? MethodDispatchResult{driver.SetHexDumps(*value)}
                     : MethodDispatchResult{kIOReturnBadArgument};
    case kMethodSetAudioAutoStart:
        return value ? MethodDispatchResult{driver.SetAudioAutoStart(*value)}
                     : MethodDispatchResult{kIOReturnBadArgument};
    default:
        return std::nullopt;
    }
}

kern_return_t HandleGetAudioAutoStart(ASFWDriver& driver,
                                      IOUserClientMethodArguments* arguments) {
    if (!arguments->scalarOutput || arguments->scalarOutputCount < 1) {
        return kIOReturnBadArgument;
    }

    uint32_t enabled = 0;
    const kern_return_t kr = driver.GetAudioAutoStart(&enabled);
    if (kr == kIOReturnSuccess) {
        arguments->scalarOutput[0] = enabled;
        arguments->scalarOutputCount = 1;
    }
    return kr;
}

kern_return_t HandleGetLogConfig(ASFWDriver& driver,
                                 IOUserClientMethodArguments* arguments) {
    if (!arguments->scalarOutput || arguments->scalarOutputCount < 2) {
        return kIOReturnBadArgument;
    }

    uint32_t asyncVerbosity = 0;
    uint32_t hexDumpsEnabled = 0;
    uint32_t isochVerbosity = 0;
    const kern_return_t kr =
        driver.GetLogConfig(&asyncVerbosity, &hexDumpsEnabled, &isochVerbosity);
    if (kr != kIOReturnSuccess) {
        return kr;
    }

    arguments->scalarOutput[0] = asyncVerbosity;
    arguments->scalarOutput[1] = hexDumpsEnabled;
    if (arguments->scalarOutputCount >= 4) {
        arguments->scalarOutput[2] = isochVerbosity;
        arguments->scalarOutput[3] = 0;  // reserved (was the removed dev TX-verifier flag)
        arguments->scalarOutputCount = 4;
    } else if (arguments->scalarOutputCount >= 3) {
        arguments->scalarOutput[2] = isochVerbosity;
        arguments->scalarOutputCount = 3;
    } else {
        arguments->scalarOutputCount = 2;
    }

    return kr;
}

MethodDispatchResult DispatchDriverControlMethods(ASFWDriver& driver,
                                                  IOUserClientMethodArguments* arguments,
                                                  uint64_t selector) {
    if (selector == kMethodGetDriverVersion) {
        return HandleGetDriverVersion(arguments);
    }

    if (const auto setterResult =
            DispatchDriverScalarSetters(driver, arguments, selector);
        setterResult.has_value()) {
        return setterResult;
    }

    switch (selector) {
    case kMethodStartAudioStreaming:
    case kMethodStopAudioStreaming: {
        const auto guid = GetFirstScalarInput(arguments);
        if (!guid.has_value() || *guid == 0) {
            return MethodDispatchResult{kIOReturnBadArgument};
        }
        return MethodDispatchResult{selector == kMethodStartAudioStreaming
                                        ? driver.StartAudioStreaming(*guid)
                                        : driver.StopAudioStreaming(*guid)};
    }
    case kMethodGetAudioAutoStart:
        return HandleGetAudioAutoStart(driver, arguments);
    case kMethodGetLogConfig:
        return HandleGetLogConfig(driver, arguments);
    default:
        return std::nullopt;
    }
}

MethodDispatchResult DispatchIsochMethods(ASFW::UserClient::UserClientRuntimeState& runtimeState,
                                          IOUserClientMethodArguments* arguments,
                                          uint64_t selector) {
    switch (selector) {
    case kMethodTestIRMAllocation:
        return runtimeState.Isoch().TestIRMAllocation(arguments);
    case kMethodTestIRMRelease:
        return runtimeState.Isoch().TestIRMRelease(arguments);
    case kMethodTestCMPConnectOPCR:
        return runtimeState.Isoch().TestCMPConnectOPCR(arguments);
    case kMethodTestCMPDisconnectOPCR:
        return runtimeState.Isoch().TestCMPDisconnectOPCR(arguments);
    case kMethodTestCMPConnectIPCR:
        return runtimeState.Isoch().TestCMPConnectIPCR(arguments);
    case kMethodTestCMPDisconnectIPCR:
        return runtimeState.Isoch().TestCMPDisconnectIPCR(arguments);
    case kMethodStartIsochReceive:
        return runtimeState.Isoch().StartIsochReceive(arguments);
    case kMethodStopIsochReceive:
        return runtimeState.Isoch().StopIsochReceive(arguments);
    case kMethodStartIsochTransmit:
        return runtimeState.Isoch().StartIsochTransmit(arguments);
    case kMethodStopIsochTransmit:
        return runtimeState.Isoch().StopIsochTransmit(arguments);
    case kMethodMotuCapture:
        return runtimeState.Isoch().MotuCapture(arguments);
    case kMethodStartDVCapture:
        return runtimeState.Isoch().StartDVCapture(arguments);
    case kMethodStopDVCapture:
        return runtimeState.Isoch().StopDVCapture(arguments);
    default:
        return std::nullopt;
    }
}

constexpr uint64_t kMethodDiagGetBusContract      = 1000;
constexpr uint64_t kMethodDiagGetTopology         = 1001;
constexpr uint64_t kMethodDiagGetRoleCoordinator  = 1002;
constexpr uint64_t kMethodDiagGetOHCI             = 1003;
constexpr uint64_t kMethodDiagGetPHY              = 1004;
constexpr uint64_t kMethodDiagGetCSRContract      = 1005;
constexpr uint64_t kMethodDiagGetAsyncTrace       = 1006;
constexpr uint64_t kMethodDiagGetInboundCSRStats  = 1007;
constexpr uint64_t kMethodDiagClearAsyncTrace     = 1008;
constexpr uint64_t kMethodDiagGetBusManager       = 1009;
constexpr uint64_t kMethodDiagGetPostResetTiming  = 1010;
constexpr uint64_t kMethodDiagGetLogRecords       = 1011;
constexpr uint64_t kMethodDiagGetLogStats         = 1012;
constexpr uint64_t kMethodDiagGetAudioTelemetry   = 1013;
constexpr uint64_t kMethodDiagGetLogCatalog       = 1014;
constexpr uint64_t kMethodDiagGetDiceReceiverLock = 1015;
constexpr uint64_t kMethodDiagRequestDiceReceiverDump = 1016;
constexpr uint64_t kMethodDiagGetDiceReceiverDump = 1017;

MethodDispatchResult DispatchDiagnosticsMethods(
    ASFW::UserClient::UserClientRuntimeState& runtimeState,
    IOUserClientMethodArguments* arguments, uint64_t selector) {
    switch (selector) {
    case kMethodDiagGetBusContract:
        return runtimeState.Diagnostics().GetBusContract(arguments);
    case kMethodDiagGetTopology:
        return runtimeState.Diagnostics().GetTopology(arguments);
    case kMethodDiagGetRoleCoordinator:
        return runtimeState.Diagnostics().GetRoleCoordinator(arguments);
    case kMethodDiagGetOHCI:
        return runtimeState.Diagnostics().GetOHCI(arguments);
    case kMethodDiagGetPHY:
        return runtimeState.Diagnostics().GetPHY(arguments);
    case kMethodDiagGetCSRContract:
        return runtimeState.Diagnostics().GetCSRContract(arguments);
    case kMethodDiagGetAsyncTrace:
        return runtimeState.Diagnostics().GetAsyncTrace(arguments);
    case kMethodDiagGetInboundCSRStats:
        return runtimeState.Diagnostics().GetInboundCSRStats(arguments);
    case kMethodDiagClearAsyncTrace:
        return runtimeState.Diagnostics().ClearAsyncTrace(arguments);
    case kMethodDiagGetBusManager:
        return runtimeState.Diagnostics().GetBusManager(arguments);
    case kMethodDiagGetPostResetTiming:
        return runtimeState.Diagnostics().GetPostResetTiming(arguments);
    case kMethodDiagGetLogRecords:
        return runtimeState.Diagnostics().GetLogRecords(arguments);
    case kMethodDiagGetLogStats:
        return runtimeState.Diagnostics().GetLogStats(arguments);
    case kMethodDiagGetAudioTelemetry:
        return runtimeState.Diagnostics().GetAudioTelemetry(arguments);
    case kMethodDiagGetDiceReceiverLock:
        return runtimeState.Diagnostics().GetDiceReceiverLock(arguments);
    case kMethodDiagRequestDiceReceiverDump:
        return runtimeState.Diagnostics().RequestDiceReceiverDump(arguments);
    case kMethodDiagGetDiceReceiverDump:
        return runtimeState.Diagnostics().GetDiceReceiverDump(arguments);
    case kMethodDiagGetLogCatalog:
        return runtimeState.Diagnostics().GetLogCatalog(arguments);
    default:
        return std::nullopt;
    }
}

} // namespace

bool ASFWDriverUserClient::init() {
    if (!super::init()) {
        return false;
    }

    ivars = IONewZero(ASFWDriverUserClient_IVars, 1);
    if (!ivars) {
        return false;
    }

    ivars->statusRegistered = false;
    ivars->statusAction = nullptr;
    ivars->transactionListenerRegistered = false;
    ivars->transactionAction = nullptr;
    ivars->actionLock = IOLockAlloc();
    if (!ivars->actionLock) {
        IOSafeDeleteNULL(ivars, ASFWDriverUserClient_IVars, 1);
        return false;
    }
    ivars->stopping = false;
    ivars->audioObserverGuid = 0;
    ivars->audioObserverMappingGeneration = 0;
    ivars->audioObserverMemoryRequested = false;

    auto runtimeState = std::make_unique<ASFW::UserClient::UserClientRuntimeState>();
    if (!runtimeState || !runtimeState->IsValid()) {
        if (ivars->actionLock) {
            IOLockFree(ivars->actionLock);
            ivars->actionLock = nullptr;
        }
        IOSafeDeleteNULL(ivars, ASFWDriverUserClient_IVars, 1);
        return false;
    }
    ivars->runtimeState = runtimeState.release();

    return true;
}

void ASFWDriverUserClient::free() {
    ASFW_LOG(UserClient, "[Lifecycle] ASFWDriverUserClient free obj=%p", this);
    ASFW::Protocols::AVC::FeatureChangeNotifications::Shared().Unregister(this);
    ASFW::Audio::Controls::ControlNotifications::Shared().Unregister(this);
    if (ivars) {
        if (ivars->driver && ivars->statusRegistered) {
            ivars->driver->UnregisterStatusListener(this);
        }
        if (ivars->actionLock) {
            IOLockLock(ivars->actionLock);
            ivars->stopping = true;
            if (ivars->statusAction) {
                ivars->statusAction->release();
                ivars->statusAction = nullptr;
            }
            if (ivars->transactionAction) {
                ivars->transactionAction->release();
                ivars->transactionAction = nullptr;
            }
            IOLockUnlock(ivars->actionLock);
            IOLockFree(ivars->actionLock);
            ivars->actionLock = nullptr;
        }

        if (ivars->runtimeState) {
            auto runtimeState =
                std::unique_ptr<ASFW::UserClient::UserClientRuntimeState>(
                    static_cast<ASFW::UserClient::UserClientRuntimeState*>(ivars->runtimeState));
            runtimeState->ReleaseOwner(this);
            ivars->runtimeState = nullptr;
        }
        IOSafeDeleteNULL(ivars, ASFWDriverUserClient_IVars, 1);
    }
    super::free();
}

kern_return_t IMPL(ASFWDriverUserClient, Start) {
    ASFW::Protocols::AVC::FeatureChangeNotifications::Shared().Unregister(this);
    ASFW::Audio::Controls::ControlNotifications::Shared().Unregister(this);
    // Not inside ASFW_LOG: it evaluates its arguments twice (ring and os_log).
    ++ivars->startCount;
    ASFW_LOG(UserClient, "[Lifecycle] Start client=%p provider=%p count=%u", this, provider, ivars->startCount);
    kern_return_t ret = Start(provider, SUPERDISPATCH);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    // Store typed reference to driver
    ivars->driver = OSDynamicCast(ASFWDriver, provider);
    if (!ivars->driver) {
        return kIOReturnError;
    }

    if (ivars->actionLock) {
        IOLockLock(ivars->actionLock);
        ivars->stopping = false;
        IOLockUnlock(ivars->actionLock);
    }

    ivars->statusRegistered = false;
    if (ivars->statusAction) {
        ivars->statusAction->release();
        ivars->statusAction = nullptr;
    }

    auto* runtimeState = ASFW::UserClient::GetRuntimeState(this);
    if (!runtimeState || !runtimeState->BindDriver(ivars->driver, this)) {
        ASFW_LOG(UserClient, "Start() failed to initialize runtime state");
        return kIOReturnNoMemory;
    }

    ASFW_LOG(UserClient, "Start() completed - runtime state initialized");
    return kIOReturnSuccess;
}

kern_return_t IMPL(ASFWDriverUserClient, Stop) {
    ASFW::Protocols::AVC::FeatureChangeNotifications::Shared().Unregister(this);
    ASFW::Audio::Controls::ControlNotifications::Shared().Unregister(this);
    IOLockLock(ivars->actionLock);
    const auto transactionHolds = ivars->transactionHolds;
    IOLockUnlock(ivars->actionLock);
    ++ivars->stopCount;
    ASFW_LOG(UserClient, "[Lifecycle] Stop client=%p provider=%p starts=%u stops=%u transactionHolds=%u",
             this, provider, ivars->startCount, ivars->stopCount, transactionHolds);
    if (ivars && ivars->actionLock) {
        IOLockLock(ivars->actionLock);
        ivars->stopping = true;
        ivars->statusRegistered = false;
        ivars->transactionListenerRegistered = false;
        if (ivars->statusAction) {
            ivars->statusAction->release();
            ivars->statusAction = nullptr;
        }
        if (ivars->transactionAction) {
            ivars->transactionAction->release();
            ivars->transactionAction = nullptr;
        }
        IOLockUnlock(ivars->actionLock);
    }

    if (ivars && ivars->driver) {
        ivars->driver->UnregisterStatusListener(this);
        ivars->driver = nullptr;
    }
    if (auto* runtimeState = ASFW::UserClient::GetRuntimeState(this); runtimeState != nullptr) {
        runtimeState->ReleaseOwner(this);
        runtimeState->ResetHandlers();
    }

    const auto kr = Stop(provider, SUPERDISPATCH);
    ASFW_LOG(UserClient, "[Lifecycle] superclass Stop completed client=%p provider=%p kr=0x%08x", this, provider, kr);
    return kr;
}

kern_return_t ASFWDriverUserClient::ExternalMethod(uint64_t selector,
                                                   IOUserClientMethodArguments* arguments,
                                                   const IOUserClientMethodDispatch* dispatch,
                                                   OSObject* target, void* reference) {
    (void)dispatch;
    (void)target;
    (void)reference;

    ASFW_LOG_V3(UserClient, "ExternalMethod called: selector=%llu", selector);

    if (!ivars || !ivars->driver) {
        ASFW_LOG(UserClient, "ExternalMethod: Not ready (ivars=%p driver=%p)", ivars,
                 ivars ? ivars->driver : nullptr);
        return kIOReturnNotReady;
    }

    auto* runtimeState = ASFW::UserClient::GetRuntimeState(this);
    if (runtimeState == nullptr || !runtimeState->HandlersReady()) {
        return kIOReturnNotReady;
    }

    if (auto result = DispatchBusResetMethods(*runtimeState, arguments, selector)) {
        return *result;
    }
    if (auto result = DispatchTopologyMethods(*runtimeState, arguments, selector)) {
        return *result;
    }
    if (auto result = DispatchStatusMethods(*runtimeState, *this, arguments, selector)) {
        return *result;
    }
    if (auto result = DispatchTransactionMethods(*runtimeState, *this, arguments, selector)) {
        return *result;
    }
    if (auto result = DispatchConfigRomMethods(*runtimeState, arguments, selector)) {
        return *result;
    }
    if (auto result = DispatchAVCMethods(*runtimeState, arguments, selector)) {
        return *result;
    }
    if (auto result = DispatchDriverControlMethods(*ivars->driver, arguments, selector)) {
        return *result;
    }
    if (auto result = DispatchIsochMethods(*runtimeState, arguments, selector)) {
        return *result;
    }
    if (auto result = DispatchDiagnosticsMethods(*runtimeState, arguments, selector)) {
        return *result;
    }

    if (selector == kMethodSelectAudioObserver) {
        if (!arguments || !arguments->scalarInput || arguments->scalarInputCount < 1 ||
            arguments->scalarInput[0] == 0) {
            return kIOReturnBadArgument;
        }
        const uint64_t guid = arguments->scalarInput[0];
        IOLockLock(ivars->actionLock);
        if (ivars->stopping) {
            IOLockUnlock(ivars->actionLock);
            return kIOReturnNotReady;
        }
        if (ivars->audioObserverMemoryRequested && ivars->audioObserverGuid != guid) {
            IOLockUnlock(ivars->actionLock);
            return kIOReturnBusy;
        }
        if (ivars->audioObserverGuid != guid) {
            ivars->audioObserverGuid = guid;
            ivars->audioObserverMappingGeneration = 0;
            ivars->audioObserverMemoryRequested = false;
        }
        IOLockUnlock(ivars->actionLock);
        return kIOReturnSuccess;
    }

    if (selector == kMethodGetAudioObserverState) {
        if (!arguments || !arguments->scalarOutput || arguments->scalarOutputCount < 9) {
            return kIOReturnBadArgument;
        }
        uint64_t guid = 0;
        uint64_t mappingGeneration = 0;
        IOLockLock(ivars->actionLock);
        guid = ivars->audioObserverGuid;
        mappingGeneration = ivars->audioObserverMappingGeneration;
        IOLockUnlock(ivars->actionLock);
        if (guid == 0) {
            return kIOReturnNotReady;
        }

        uint64_t writeEndFrame = 0;
        uint64_t oldestValidFrame = 0;
        uint64_t sessionEpoch = 0;
        uint64_t discontinuityEpoch = 0;
        uint64_t currentMemoryGeneration = 0;
        uint32_t activeRingFrames = 0;
        uint32_t channels = 0;
        uint32_t sampleRateHz = 0;
        const kern_return_t kr = ivars->driver->CopyAudioObserverState(
            guid, &writeEndFrame, &oldestValidFrame, &sessionEpoch,
            &discontinuityEpoch, &currentMemoryGeneration,
            &activeRingFrames, &channels, &sampleRateHz);
        if (kr != kIOReturnSuccess) {
            return kr;
        }
        arguments->scalarOutput[0] = writeEndFrame;
        arguments->scalarOutput[1] = oldestValidFrame;
        arguments->scalarOutput[2] = sessionEpoch;
        arguments->scalarOutput[3] = discontinuityEpoch;
        arguments->scalarOutput[4] = currentMemoryGeneration;
        arguments->scalarOutput[5] = mappingGeneration;
        arguments->scalarOutput[6] = activeRingFrames;
        arguments->scalarOutput[7] = channels;
        arguments->scalarOutput[8] = sampleRateHz;
        arguments->scalarOutputCount = 9;
        return kIOReturnSuccess;
    }

    // main's SBP2 address-space management methods (46-49), wired into DICE's
    // dispatch-helper ExternalMethod.
    switch (selector) {
    case kMethodAllocateAddressRange:
        return runtimeState->SBP2().AllocateAddressRange(arguments, this);
    case kMethodDeallocateAddressRange:
        return runtimeState->SBP2().DeallocateAddressRange(arguments, this);
    case kMethodReadIncomingData:
        return runtimeState->SBP2().ReadIncomingData(arguments, this);
    case kMethodWriteLocalData:
        return runtimeState->SBP2().WriteLocalData(arguments, this);
    case kMethodCreateSBP2Session:
        return runtimeState->SBP2().CreateSBP2Session(arguments, this);
    case kMethodStartSBP2Login:
        return runtimeState->SBP2().StartSBP2Login(arguments, this);
    case kMethodGetSBP2SessionState:
        return runtimeState->SBP2().GetSBP2SessionState(arguments, this);
    case kMethodSubmitSBP2Inquiry:
        return runtimeState->SBP2().SubmitSBP2Inquiry(arguments, this);
    case kMethodGetSBP2InquiryResult:
        return runtimeState->SBP2().GetSBP2InquiryResult(arguments, this);
    case kMethodSubmitSBP2Command:
        return runtimeState->SBP2().SubmitSBP2Command(arguments, this);
    case kMethodGetSBP2CommandResult:
        return runtimeState->SBP2().GetSBP2CommandResult(arguments, this);
    case kMethodSubmitSBP2TaskManagement:
        return runtimeState->SBP2().SubmitSBP2TaskManagement(arguments, this);
    case kMethodReleaseSBP2Session:
        return runtimeState->SBP2().ReleaseSBP2Session(arguments, this);
    default:
        break;
    }

    return kIOReturnBadArgument;
}

// LOCALONLY user-client ABI entry point.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
kern_return_t ASFWDriverUserClient::AsyncRead(uint16_t destinationID, uint16_t addressHi,
                                              uint32_t addressLo, uint32_t length,
                                              uint16_t* handle) {
    // LOCALONLY method - implementation is in TransactionHandler via ExternalMethod case 8
    // This should never be called directly
    if (handle) {
        *handle = 0;
    }
    return kIOReturnUnsupported;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
kern_return_t ASFWDriverUserClient::AsyncWrite(uint16_t destinationID, uint16_t addressHi,
                                               uint32_t addressLo, uint32_t length,
                                               const uint8_t* payload, uint16_t* handle) {
    // LOCALONLY method - implementation is in TransactionHandler via ExternalMethod case 9
    // This should never be called directly
    if (handle) {
        *handle = 0;
    }
    return kIOReturnUnsupported;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
kern_return_t ASFWDriverUserClient::AsyncCompareSwap(uint16_t destinationID, uint16_t addressHi,
                                                     uint32_t addressLo, uint8_t size,
                                                     const uint8_t* compareValue, const uint8_t* newValue, // NOLINT(bugprone-easily-swappable-parameters)
                                                     uint16_t* handle, uint8_t* locked) {
    // LOCALONLY method - implementation is in TransactionHandler via ExternalMethod case 17
    // This should never be called directly
    if (handle) {
        *handle = 0;
    }
    if (locked) {
        *locked = 0;
    }
    return kIOReturnUnsupported;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
void ASFWDriverUserClient::NotifyStatus(uint64_t sequence, uint32_t reason) {
    if (!ivars || !ivars->actionLock) {
        return;
    }

    OSAction* action = nullptr;
    IOLockLock(ivars->actionLock);
    if (!ivars->stopping && ivars->statusRegistered && ivars->statusAction) {
        action = ivars->statusAction;
        action->retain();
    }
    IOLockUnlock(ivars->actionLock);

    if (!action) {
        return;
    }

    IOUserClientAsyncArgumentsArray data{};
    data[0] = sequence;
    data[1] = reason;
    AsyncCompletion(action, kIOReturnSuccess, data, 2);
    action->release();
}

// Shares the existing status action, but carries the confirmed value rather
// than asking the app to poll a snapshot. 0x4354524c = "CTRL" discriminant.
void ASFWDriverUserClient::NotifyControlParameterChanged(uint64_t guid, uint64_t revision,
    uint64_t sequence, uint32_t parameterId, uint64_t kind, uint64_t bits, uint32_t origin) {
    if (!ivars || !ivars->actionLock) return;
    OSAction* action = nullptr;
    IOLockLock(ivars->actionLock);
    if (!ivars->stopping && ivars->statusRegistered && ivars->statusAction) {
        action = ivars->statusAction;
        action->retain();
    }
    IOLockUnlock(ivars->actionLock);
    if (!action) return;
    IOUserClientAsyncArgumentsArray data{};
    data[0] = sequence; data[1] = 0x4354524c;
    data[2] = guid; data[3] = revision; data[4] = parameterId;
    data[5] = kind; data[6] = bits; data[7] = origin;
    AsyncCompletion(action, kIOReturnSuccess, data, 8);
    action->release();
}

void ASFWDriverUserClient::NotifyTransactionComplete(uint16_t handle, uint32_t status) {
    if (!ivars || !ivars->actionLock) {
        return;
    }

    ASFW_LOG(UserClient, "NotifyTransactionComplete: handle=0x%04x status=0x%08x", handle, status);

    OSAction* action = nullptr;
    IOLockLock(ivars->actionLock);
    if (!ivars->stopping && ivars->transactionListenerRegistered && ivars->transactionAction) {
        action = ivars->transactionAction;
        action->retain();
    }
    IOLockUnlock(ivars->actionLock);

    if (!action) {
        return;
    }

    IOUserClientAsyncArgumentsArray data{};
    data[0] = handle;
    data[1] = status;
    AsyncCompletion(action, kIOReturnSuccess, data, 2);
    action->release();
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
kern_return_t ASFWDriverUserClient::GetTransactionResult(uint16_t handle, uint32_t* status,
                                                         uint32_t* dataLength, uint8_t* data,
                                                         uint32_t maxDataLength) {
    // LOCALONLY method - implementation is in TransactionHandler via ExternalMethod case 12
    // This should never be called directly
    if (status)
        *status = 0;
    if (dataLength)
        *dataLength = 0;
    return kIOReturnUnsupported;
}

kern_return_t IMPL(ASFWDriverUserClient, CopyClientMemoryForType) {
    if (!memory) {
        return kIOReturnBadArgument;
    }

    if (!ivars || !ivars->driver) {
        return kIOReturnNotReady;
    }

    // Type 0: shared status memory. Type 1: DV capture ring. Type 2: the
    // selected audio endpoint's existing output ring, mapped read-only.
    if (type == 0) {
        return ivars->driver->CopySharedStatusMemory(options, memory);
    }
    if (type == 1) {
        const uint64_t ownerToken = static_cast<uint64_t>(
            reinterpret_cast<uintptr_t>(this));
        return ivars->driver->CopyDVCaptureMemory(
            ownerToken, options, memory);
    }
    if (type == 2) {
        uint64_t guid = 0;
        IOLockLock(ivars->actionLock);
        guid = ivars->audioObserverGuid;
        const bool stopping = ivars->stopping;
        IOLockUnlock(ivars->actionLock);
        if (stopping || guid == 0) {
            return kIOReturnNotReady;
        }
        uint64_t mappingGeneration = 0;
        const kern_return_t kr = ivars->driver->CopyAudioObserverMemory(
            guid, &mappingGeneration, memory);
        if (kr != kIOReturnSuccess) {
            return kr;
        }
        if (options) {
            *options = kIOUserClientMemoryReadOnly;
        }
        IOLockLock(ivars->actionLock);
        ivars->audioObserverMappingGeneration = mappingGeneration;
        ivars->audioObserverMemoryRequested = true;
        IOLockUnlock(ivars->actionLock);
        return kIOReturnSuccess;
    }
    return kIOReturnUnsupported;
}

// Note: GetDiscoveredDevices is handled in ExternalMethod (selector 16), no stub needed
