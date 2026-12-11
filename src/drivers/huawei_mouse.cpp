// HUAWEI Mouse CD28 / CD28S (NearLink dongle & wired USB, VID 12D1).
//
// Supported PIDs and control collections:
//   - Wired USB:       12D1:10DA, 12D1:10DC -> UsagePage 0xFF01 (verified on 10DC; 0xFFB0 fallback), Report ID 0x04
//   - NearLink dongle: 12D1:10DB, 12D1:10DD -> UsagePage 0xFFB3, Report ID 0x05
//
// 64-byte HID frame (buf[0..63]):
//   [0]    reportId (0x04 wired, 0x05 dongle)
//   [1..2] little-endian uint16 checksum = sum(buf[3..63]) & 0xFFFF
//   [3]    cmd
//   [4]    length
//   [5..6] little-endian uint16 addr
//   [7]    status (0x00 request; 0xFF / 0xFE error on response)
//   [8..63] payload
//
// Read-only commands used here:
//   - 0xAA (dongle online ping): req [id, AA, 00, AA, 00, 00, 00, 00]
//       reply[8] == 0xFF -> awake; 0x00 -> asleep
//   - 0x1A (battery & power):    req [id, 20, 00, 1A, 06, 00, 00, 00]
//       reply[8] = battery 0..100, reply[9] = powerState (1 = charging)
//
// Protocol reference: peryixing-lab/GoPlay-macOS (docs/protocol.md, GoPlayProtocol.swift),
// reverse-engineered from HUAWEI GoPlay 13.0.5.185 and verified on CD28 / CD28S.
#include "drivers.h"

namespace {

constexpr USHORT kVid = 0x12D1;

struct ModeSpec {
    USHORT pid;
    USHORT usagePage;
    USHORT altUsagePage;
    BYTE reportId;
    bool isDongle;
};

constexpr ModeSpec kModes[] = {
    { 0x10DA, 0xFF01, 0xFFB0, 0x04, false },
    { 0x10DC, 0xFF01, 0xFFB0, 0x04, false },
    { 0x10DB, 0xFFB3, 0x0000, 0x05, true },
    { 0x10DD, 0xFFB3, 0x0000, 0x05, true },
};

bool AwaitReply(HidDev& d, BYTE reportId, BYTE cmd, std::vector<BYTE>& reply, int timeoutMs) {
    const ULONGLONG end = GetTickCount64() + (ULONGLONG)timeoutMs;
    while (true) {
        const ULONGLONG now = GetTickCount64();
        if (now >= end) return false;
        if (d.Read(reply, (int)(end - now)) < 0) continue;
        if (reply.size() >= 10 && reply[0] == reportId && reply[3] == cmd) {
            return reply[7] != 0xFF && reply[7] != 0xFE;
        }
    }
}

}  // namespace

void PollHuaweiMouse(PollContext& ctx) {
    bool wiredReported = false;
    for (const ModeSpec& m : kModes) {
        if (ctx.IsClaimed(kVid, m.pid)) continue;
        if (m.isDongle && wiredReported) {
            ctx.Claim(kVid, m.pid);
            continue;
        }
        auto colls = ctx.Find(kVid, m.pid, [&](const HidColl& h) {
            bool pageMatch = h.page() == m.usagePage || (m.altUsagePage && h.page() == m.altUsagePage);
            return pageMatch && h.inLen() >= 64 && h.outLen() >= 64;
        });
        for (const HidColl* c : colls) {
            HidDev d;
            if (!d.Open(*c)) continue;
            d.Flush();

            std::wstring name = HidProduct(*c);
            if (name.empty()) name = L"HUAWEI Mouse CD28";

            DeviceStatus s;
            s.key = L"huawei:cd28";
            s.name = name;
            s.via = m.isDongle ? L"2.4 GHz receiver" : L"USB cable";
            s.kind = DeviceKind::Mouse;
            s.vid = kVid;
            s.graceSec = 300;

            std::vector<BYTE> reply;
            if (m.isDongle) {
                if (d.Write({ m.reportId, 0xAA, 0x00, 0xAA, 0x00, 0x00, 0x00, 0x00 }) &&
                    AwaitReply(d, m.reportId, 0xAA, reply, 300) && reply[8] == 0x00) {
                    s.asleep = true;
                    ctx.Add(s, kVid, m.pid);
                    break;
                }
            }

            bool ok = false;
            for (int attempt = 0; attempt < 2 && !ok; ++attempt) {
                if (!d.Write({ m.reportId, 0x20, 0x00, 0x1A, 0x06, 0x00, 0x00, 0x00 })) break;
                ok = AwaitReply(d, m.reportId, 0x1A, reply, 500);
            }
            if (!ok || reply[8] > 100) continue;

            s.percent = Clamp100(reply[8]);
            s.charging = (reply[9] == 1);
            ctx.Add(s, kVid, m.pid);
            if (!m.isDongle) wiredReported = true;
            break;
        }
    }
}
