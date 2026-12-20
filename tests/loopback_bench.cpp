// Loopback benchmark against a real JoyReceiver++ process.
//
// Performs the same UDP handshake as JoySender, then streams XUSB reports at a
// configurable rate (default 1000 Hz) while counting feedback packets and (when
// available) XInput state changes on the virtual pad.
//
// Build (x64 Native Tools prompt):
//   cl /O2 /EHsc /std:c++17 /I..\Dependencies\include loopback_bench.cpp
#include "Pacing.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <xinput.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#pragma comment(lib, "ws2_32.lib")

#pragma pack(push, 1)
struct SIGPacket {
    uint8_t  type;
    uint16_t session_id;
    uint16_t seq_number;
    uint16_t ack_number;
    uint8_t  payload_size;
    char     payload[12];
};
struct XUSBReport {
    uint16_t wButtons;
    uint8_t  bLeftTrigger;
    uint8_t  bRightTrigger;
    int16_t  sThumbLX;
    int16_t  sThumbLY;
    int16_t  sThumbRX;
    int16_t  sThumbRY;
};
#pragma pack(pop)

static_assert(sizeof(XUSBReport) == 12, "XUSB_REPORT wire size changed");
static_assert(sizeof(SIGPacket) == 20, "SIGPacket wire size changed");

enum : uint8_t { PKT_SYN = 1, PKT_SYN_ACK = 2, PKT_ACK = 3, PKT_ALIVE = 4, PKT_HANGUP = 5 };

static SIGPacket make_packet(uint8_t type, uint16_t session = 0) {
    SIGPacket p{};
    p.type = type;
    p.session_id = session;
    return p;
}

#ifndef XUSER_MAX_COUNT
#define XUSER_MAX_COUNT 4
#endif

using XInputGetStateFn = DWORD (WINAPI*)(DWORD, XINPUT_STATE*);

int main(int argc, char** argv) {
    const int port = argc > 1 ? std::atoi(argv[1]) : 5055;
    const int hz = argc > 2 ? std::atoi(argv[2]) : 1000;
    const double seconds = argc > 3 ? std::atof(argv[3]) : 5.0;
    if (port <= 0 || hz <= 0 || seconds <= 0) {
        std::printf("usage: loopback_bench [port] [hz] [seconds]\n");
        return 2;
    }

    TimerResolutionScope timerResolution(1);
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::printf("WSAStartup failed\n");
        return 2;
    }

    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) {
        std::printf("socket() failed: %d\n", WSAGetLastError());
        return 2;
    }

    DWORD timeoutMs = 1500;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));

    sockaddr_in server{};
    server.sin_family = AF_INET;
    server.sin_port = htons(static_cast<u_short>(port));
    inet_pton(AF_INET, "127.0.0.1", &server.sin_addr);

    auto send_raw = [&](const void* data, int len) -> int {
        return sendto(sock, (const char*)data, len, 0, (sockaddr*)&server, sizeof(server));
    };

    // --- Handshake (mirrors UDPConnection::establish_connection / handshake_client) ---
    const uint16_t session = 69420;
    char hello = 0;
    send_raw(&hello, 1);
    SIGPacket syn = make_packet(PKT_SYN, session);
    send_raw(&syn, sizeof(syn));

    bool handshakeOk = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < deadline) {
        SIGPacket rx{};
        int n = recvfrom(sock, (char*)&rx, sizeof(rx), 0, nullptr, nullptr);
        if (n == (int)sizeof(rx) && rx.type == PKT_SYN_ACK && rx.session_id == session) {
            handshakeOk = true;
            break;
        }
    }
    if (!handshakeOk) {
        std::printf("handshake failed: no SYN_ACK (is JoyReceiver++ running on port %d?)\n", port);
        closesocket(sock);
        WSACleanup();
        return 1;
    }
    SIGPacket ack = make_packet(PKT_ACK, session);
    send_raw(&ack, sizeof(ack));

    // Operating mode + client timing string, same format JoySender sends.
    char settings[32];
    int settingsLen = std::snprintf(settings, sizeof(settings), "%d:1", hz);
    send_raw(settings, settingsLen);

    bool serverReady = false;
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < deadline) {
        char buf[64]{};
        int n = recvfrom(sock, buf, sizeof(buf), 0, nullptr, nullptr);
        if (n >= 12 && std::memcmp(buf, "Go for Joy!", 11) == 0) {
            serverReady = true;
            break;
        }
    }
    if (!serverReady) {
        std::printf("handshake incomplete: receiver did not answer 'Go for Joy!' (ViGEmBus available?)\n");
        closesocket(sock);
        WSACleanup();
        return 1;
    }
    std::printf("handshake ok: receiver accepted %d Hz XBOX mode\n", hz);

    // Non-blocking from here on; feedback datagrams are drained every iteration.
    u_long nonBlocking = 1;
    ioctlsocket(sock, FIONBIO, &nonBlocking);

    HMODULE xinputModule = LoadLibraryW(L"xinput1_4.dll");
    if (!xinputModule) xinputModule = LoadLibraryW(L"xinput1_3.dll");
    XInputGetStateFn xinputGetState = xinputModule
        ? (XInputGetStateFn)GetProcAddress(xinputModule, "XInputGetState")
        : nullptr;
    if (!xinputGetState) std::printf("note: XInput not available, skipping virtual pad state measure\n");

    FramePacer pacer;
    pacer.set_rate(hz);
    pacer.reset();

    XUSBReport report{};
    uint32_t feedbackPackets = 0;
    uint32_t sendFailures = 0;
    uint32_t xinputUpdates = 0;
    DWORD lastPacketNumber[4] = { 0, 0, 0, 0 };
    bool xinputSeen[4] = { false, false, false, false };

    const auto start = std::chrono::steady_clock::now();
    uint64_t frames = 0;
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < seconds) {
        ++frames;
        // Vary the report every frame so ViGEm always has a new state to submit.
        report.wButtons = static_cast<uint16_t>(frames & 0x0FFF);
        report.sThumbLX = static_cast<int16_t>((frames * 37) % 60000 - 30000);
        report.sThumbLY = static_cast<int16_t>((frames * 53) % 60000 - 30000);

        if (send_raw(&report, sizeof(report)) != (int)sizeof(report)) {
            ++sendFailures;
        }

        for (;;) {
            char buf[64];
            int n = recvfrom(sock, buf, sizeof(buf), 0, nullptr, nullptr);
            if (n < 1) break;
            if (n == 5) ++feedbackPackets;
        }

        if (xinputGetState) {
            for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
                XINPUT_STATE state{};
                if (xinputGetState(slot, &state) == ERROR_SUCCESS) {
                    if (xinputSeen[slot] && state.dwPacketNumber != lastPacketNumber[slot]) {
                        ++xinputUpdates;
                    }
                    xinputSeen[slot] = true;
                    lastPacketNumber[slot] = state.dwPacketNumber;
                }
            }
        }

        pacer.wait_next();
    }
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    SIGPacket hangup = make_packet(PKT_HANGUP);
    send_raw(&hangup, sizeof(hangup));
    Sleep(100);

    std::printf("sent=%llu  achieved=%.2f Hz  send_failures=%u\n",
                static_cast<unsigned long long>(frames), frames / elapsed, sendFailures);
    std::printf("feedback packets=%u (%.2f/s, receiver sends ~5/s)\n", feedbackPackets, feedbackPackets / elapsed);
    if (xinputGetState) {
        std::printf("XInput state changes observed=%u (%.2f updates/s)\n", xinputUpdates, xinputUpdates / elapsed);
    }
    std::printf("pacer resyncs=%llu\n", static_cast<unsigned long long>(pacer.resync_count()));

    closesocket(sock);
    if (xinputModule) FreeLibrary(xinputModule);
    WSACleanup();
    return 0;
}
