// Exercise PollHuaweiMouse with simulated HID replies; no hardware access.
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>

namespace {
std::vector<std::vector<std::vector<BYTE>>> script;  // replies queued per Write call
std::vector<std::vector<BYTE>> writes, pending;
int opens = 0;
bool openOk = true;
std::wstring productName = L"HUAWEI Mouse CD28";

HidColl Collection(USHORT pid = 0x10DD, USHORT page = 0xFFB3, USHORT len = 64) {
    HidColl c;
    c.path = L"test-huawei";
    c.vid = 0x12D1;
    c.pid = pid;
    c.caps.UsagePage = page;
    c.caps.Usage = 0x0001;
    c.caps.InputReportByteLength = len;
    c.caps.OutputReportByteLength = len;
    return c;
}

std::vector<BYTE> PingReply(BYTE reportId, BYTE awakeFlag, BYTE status = 0x00) {
    std::vector<BYTE> r(64, 0);
    r[0] = reportId;
    r[3] = 0xAA;
    r[7] = status;
    r[8] = awakeFlag;
    return r;
}

std::vector<BYTE> BatteryReply(BYTE reportId, BYTE percent, BYTE charging = 0, BYTE status = 0x00, BYTE cmd = 0x1A) {
    std::vector<BYTE> r(64, 0);
    r[0] = reportId;
    r[3] = cmd;
    r[4] = 0x06;
    r[7] = status;
    r[8] = percent;
    r[9] = charging;
    return r;
}

PollContext Poll(std::vector<std::vector<std::vector<BYTE>>> perWrite, std::vector<HidColl> colls = { Collection() }) {
    script = std::move(perWrite);
    writes.clear();
    pending.clear();
    opens = 0;
    PollContext ctx;
    ctx.colls = std::move(colls);
    PollHuaweiMouse(ctx);
    return ctx;
}
}  // namespace

bool HidDev::Open(const HidColl& c) {
    ++opens;
    if (!openOk) return false;
    c_ = c;
    h_ = reinterpret_cast<HANDLE>(1);
    overlapped_ = true;
    return true;
}
void HidDev::Close() { h_ = INVALID_HANDLE_VALUE; }
void HidDev::Flush() { pending.clear(); }
bool HidDev::Write(const std::vector<BYTE>& data, int) {
    writes.push_back(data);
    size_t i = writes.size() - 1;
    if (i < script.size()) pending = script[i];
    return true;
}
int HidDev::Read(std::vector<BYTE>& out, int timeoutMs) {
    assert(timeoutMs > 0 && timeoutMs <= 500);
    if (pending.empty()) return -1;
    out = pending.front();
    pending.erase(pending.begin());
    return (int)out.size();
}
std::wstring HidProduct(const HidColl&) { return productName; }
std::wstring Hex4(USHORT v) {
    wchar_t s[8];
    swprintf(s, 8, L"%04X", v);
    return s;
}
int Clamp100(int v) { return v < 0 ? 0 : (v > 100 ? 100 : v); }

int main() {
    const std::vector<BYTE> kDonglePing = { 0x05, 0xAA, 0x00, 0xAA, 0x00, 0x00, 0x00, 0x00 };
    const std::vector<BYTE> kDongleBat  = { 0x05, 0x20, 0x00, 0x1A, 0x06, 0x00, 0x00, 0x00 };
    const std::vector<BYTE> kWiredBat   = { 0x04, 0x20, 0x00, 0x1A, 0x06, 0x00, 0x00, 0x00 };

    // 1. NearLink dongle (10DD): awake ping -> battery 75%, discharging.
    auto ctx = Poll({ { PingReply(0x05, 0xFF) }, { BatteryReply(0x05, 75, 0) } });
    assert(writes.size() == 2 && writes[0] == kDonglePing && writes[1] == kDongleBat);
    assert(ctx.out.size() == 1);
    assert(ctx.out[0].percent == 75 && !ctx.out[0].charging && !ctx.out[0].asleep);
    assert(ctx.out[0].kind == DeviceKind::Mouse);
    assert(ctx.out[0].name == L"HUAWEI Mouse CD28");
    assert(ctx.out[0].key == L"huawei:cd28");
    assert(ctx.out[0].via == L"2.4 GHz receiver");
    assert(ctx.out[0].graceSec == 300);
    assert(ctx.IsClaimed(0x12D1, 0x10DD));

    // 2. NearLink dongle (10DB): asleep ping (0x00) -> reports asleep without querying 0x1A.
    ctx = Poll({ { PingReply(0x05, 0x00) } }, { Collection(0x10DB, 0xFFB3) });
    assert(writes.size() == 1 && writes[0] == kDonglePing);
    assert(ctx.out.size() == 1 && ctx.out[0].asleep && ctx.out[0].percent == -1);
    assert(ctx.out[0].key == L"huawei:cd28");

    // 3. Wired USB (10DC on live-verified 0xFF01, 10DA on 0xFFB0 fallback): skips 0xAA ping, charging=true.
    ctx = Poll({ { BatteryReply(0x04, 80, 1) } }, { Collection(0x10DC, 0xFF01) });
    assert(writes.size() == 1 && writes[0] == kWiredBat);
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 80 && ctx.out[0].charging && !ctx.out[0].asleep);
    assert(ctx.out[0].via == L"USB cable");
    assert(ctx.out[0].key == L"huawei:cd28");

    ctx = Poll({ { BatteryReply(0x04, 100, 1) } }, { Collection(0x10DA, 0xFFB0) });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 100 && ctx.out[0].charging);

    // 3b. Both wired cable (10DC) and NearLink dongle (10DD) plugged in: wired wins, no duplicate asleep dongle.
    ctx = Poll({ { BatteryReply(0x04, 80, 1) } }, { Collection(0x10DD, 0xFFB3), Collection(0x10DC, 0xFF01) });
    assert(opens == 1 && writes.size() == 1);
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 80 && ctx.out[0].charging && ctx.out[0].via == L"USB cable");
    assert(ctx.IsClaimed(0x12D1, 0x10DC) && ctx.IsClaimed(0x12D1, 0x10DD));

    // 4. Retry on first 0x1A timeout, skipping unrelated traffic before real reply.
    ctx = Poll({ { PingReply(0x05, 0xFF) }, {}, { BatteryReply(0x05, 50, 0, 0x00, 0x05), BatteryReply(0x05, 62, 0) } });
    assert(writes.size() == 3 && ctx.out.size() == 1 && ctx.out[0].percent == 62);

    // 5. Firmware error status (0xFF / 0xFE) or invalid percent (>100) rejected cleanly.
    ctx = Poll({ { PingReply(0x05, 0xFF) }, { BatteryReply(0x05, 50, 0, 0xFF) }, { BatteryReply(0x05, 50, 0, 0xFE) } });
    assert(ctx.out.empty() && !ctx.IsClaimed(0x12D1, 0x10DD));

    ctx = Poll({ { PingReply(0x05, 0xFF) }, { BatteryReply(0x05, 101, 0) } });
    assert(ctx.out.empty() && !ctx.IsClaimed(0x12D1, 0x10DD));

    // 6. Exclusive lock by another app (Open fails): degrades cleanly, does not claim.
    openOk = false;
    ctx = Poll({ { PingReply(0x05, 0xFF) }, { BatteryReply(0x05, 75, 0) } });
    openOk = true;
    assert(opens == 1 && ctx.out.empty() && !ctx.IsClaimed(0x12D1, 0x10DD));

    // 7. Non-matching PID or UsagePage is never opened.
    ctx = Poll({}, { Collection(0x10DD, 0xFFB0), Collection(0x9999, 0xFFB3), Collection(0x10DD, 0xFFB3, 13) });
    assert(opens == 0 && ctx.out.empty());

    puts("huawei_mouse_driver_test: ok");
    return 0;
}
