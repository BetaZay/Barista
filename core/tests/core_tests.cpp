#include "api/controller.h"
#include "api/diagnostics.h"
#include "api/media.h"
#include "drh/encoder/encoder.h"
#include "drh/server/session_server.h"
#include <iostream>
#include <stdexcept>
int main()
{
    auto check = [](bool value) { if (!value) throw std::runtime_error("core regression"); };
    check(barista::api::ValidInterfaceName("wlan0"));
    check(barista::api::ValidInterfaceName("wlan1"));
    for (auto value : {"", "../wlan0", "-x", "a b", "a\nb", "abcdefghijklmnop", ".", ".."})
        check(!barista::api::ValidInterfaceName(value));
    check(barista::api::ValidRegulatoryCountry("US"));
    for (auto value : {"", "U", "USA", "us", "00", "U1"})
        check(!barista::api::ValidRegulatoryCountry(value));
    check(barista::api::ParsePairCode("0123").has_value());
    check(barista::api::PairCodeName(*barista::api::ParsePairCode("0123")) == "0123");
    for (auto value : {"", "123", "4321", "0123\n", "-123"}) check(!barista::api::ParsePairCode(value));
    std::array<uint8_t,128> raw{};
    for (size_t offset : {6,8,10,12}) { raw[offset] = 2; raw[offset+1] = 8; }
    check(barista::DecodeInput(raw).sticks == std::array<int,4>{});
    raw[2] = 0x80; raw[80] = 0x40;
    check(barista::DecodeInput(raw).buttons == 0x408000);
    raw[6] = 0; raw[7] = 0; raw[8] = 0xff; raw[9] = 0xff;
    check(barista::DecodeInput(raw).sticks[0] == -32767);
    check(barista::DecodeInput(raw).sticks[1] == -32767);
    check(barista::DecodeInput(std::span(raw).first(80)).buttons == 0);
    check(!barista::DecodeInput(std::span(raw).first(127)).motion);
    raw[0] = 0xab; raw[1] = 0xcd;
    // Independent DRC byte fixture: acceleration Z/X/Y, then rotation Z/X/Y.
    const std::array<uint8_t, 15> sensors{
        0xa0, 0x0f, 0xc0, 0xe0, 0xa0, 0x0f, // 4000, -8000, 4000
        0x58, 0xa6, 0x02, 0x6c, 0x69, 0xff, 0x64, 0x96, 0x00 // 173656, -38548, 38500
    };
    std::copy(sensors.begin(), sensors.end(), raw.begin() + 15);
    const auto motion = *barista::DecodeInput(raw).motion;
    check(motion.sequence == 0xabcd);
    check(barista::IsNewerMotionSequence(0x2f00, 0x2fff));
    check(!barista::IsNewerMotionSequence(0x2fff, 0x2f00));
    check(barista::IsNewerMotionSequence(0x3000, 0x2fff));
    check(!barista::IsNewerMotionSequence(0x2fff, 0x3000));
    check(motion.accelerationG[0] > 1.01f && motion.accelerationG[0] < 1.03f);
    check(motion.accelerationG[1] < -0.50f && motion.accelerationG[1] > -0.52f);
    check(motion.accelerationG[2] == -motion.accelerationG[1]);
    check(motion.angularVelocityDegreesPerSecond[0] < -300.0f && motion.angularVelocityDegreesPerSecond[0] > -301.0f);
    check(motion.angularVelocityDegreesPerSecond[1] == 300.0f);
    check(motion.angularVelocityDegreesPerSecond[2] > 1353.0f && motion.angularVelocityDegreesPerSecond[2] < 1354.0f);
    const barista::api::SessionStatus status;
    check(status.apiVersion == barista::api::ApiVersion);
    check(barista::api::ParseSessionMode("real") == barista::api::SessionMode::Real);
    check(barista::api::ParseSessionMode("controller") == barista::api::SessionMode::Controller);
    check(barista::api::ParseSessionMode("game-mirroring") == barista::api::SessionMode::GameMirroring);
    check(barista::api::SessionModeName(barista::api::SessionMode::GameMirroring) == "game-mirroring");
    check(barista::api::IsMirroringMode(barista::api::SessionMode::GameMirroring));
    check(barista::api::IsMirroringMode(barista::api::SessionMode::Desktop));
    check(!barista::api::IsMirroringMode(barista::api::SessionMode::Controller));
    check(!barista::api::IsMirroringMode(barista::api::SessionMode::Real));
    check(!barista::api::ParseSessionMode("invalid"));
    check(barista::api::SessionModeName(barista::api::SessionMode::Controller) == "controller");
    check(barista::api::ParseSessionPhase("runtime") == barista::api::SessionPhase::Runtime);
    check(!barista::api::ParseSessionPhase("unknown"));
    check(status.pairingStep == barista::api::PairingStep::None);
    for (auto step : {barista::api::PairingStep::None, barista::api::PairingStep::CheckingAdapter,
                     barista::api::PairingStep::SettingUpAdapter, barista::api::PairingStep::CreatingNetwork})
        check(barista::api::ParsePairingStep(barista::api::PairingStepName(step)) == step);
    for (auto value : {"", "unknown", "creating-network|secret", "ssid=WiiU-secret"})
        check(!barista::api::ParsePairingStep(value));
    check(barista::api::SessionPhaseName(barista::api::SessionPhase::Stopping) == "stopping");
    check(barista::api::ClassifyDiagnosticMessage("adapter wlan0 lacks required 5 GHz AP capability") == "ADAPTER_UNSUPPORTED");
    check(barista::api::ClassifyDiagnosticMessage("adapter wlan0 has no usable 5 GHz AP channel because the wireless regulatory domain marks pairing channels no-IR") == "AP_REGULATORY_BLOCKED");
    check(barista::api::AdviceForDiagnostic("AP_REGULATORY_BLOCKED").action.find("country code") != std::string_view::npos);
    for (auto code : {"IWD_HANDOFF_FAILED", "IWD_RESTORE_FAILED", "AP_STOPPED_EXTERNALLY"})
    {
        check(barista::api::IsKnownDiagnosticCode(code));
        check(barista::api::DiagnosticSeverity(code) == "error");
        const auto advice = barista::api::AdviceForDiagnostic(code);
        check(advice.summary != barista::api::AdviceForDiagnostic("").summary);
        check(advice.action.find("Wi-Fi") != std::string_view::npos);
        if (std::string_view(code).starts_with("IWD_"))
            check(barista::api::ClassifyDiagnosticMessage(advice.summary) == code);
    }
    check(barista::api::ClassifyDiagnosticMessage("hostapd exited before AP became ready") == "AP_START_FAILED");
    check(barista::api::ClassifyDiagnosticMessage("pairing AP was stopped by the driver") == "AP_START_FAILED");
    check(barista::api::ClassifyDiagnosticMessage("Wi-Fi AP was stopped externally") == "AP_STOPPED_EXTERNALLY");
    check(barista::api::AdviceForDiagnostic("PAIRING_TIMEOUT").action.find("SYNC") != std::string_view::npos);
    check(barista::api::IsKnownDiagnosticCode("NETWORK_SUBNET_CONFLICT"));
    check(barista::api::DiagnosticSeverity("NETWORK_SUBNET_CONFLICT") == "warning");
    check(barista::api::AdviceForDiagnostic("NETWORK_SUBNET_CONFLICT").summary.find("192.168.1.0/24") != std::string_view::npos);
    check(barista::api::IsKnownDiagnosticCode("MEDIA_TRANSPORT_STATS"));
    check(!barista::api::IsKnownDiagnosticCode("SECRET_AABBCCDDEEFF"));
    check(barista::api::IsSafeDiagnosticDetail("Media UDP: video=120 audio=30 errors=0"));
    check(!barista::api::IsSafeDiagnosticDetail("mac=aa:bb:cc:dd:ee:ff"));
    check(!barista::api::IsSafeDiagnosticDetail("address=192.168.1.10"));
    check(!barista::api::IsSafeDiagnosticDetail("ssid=WiiU-secret"));
    const barista::api::VideoFrame frame;
    check(frame.i420.empty());
    std::cout << "Input normalization and privileged argument validation passed\n";
}
