// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// FT2232HL channel A over FTDI D2XX on Windows (spec Section 6: D2XX on Windows, never a
// virtual COM port, never WinUSB/Zadig). ftd2xx.dll comes with FTDI's driver package and is
// loaded at run time, so PeriR ships no FTDI binary or header: the few declarations below are
// written from the D2XX Programmer's Guide (function prototypes in its chapters 3-4, constant
// values in its appendix: FT_OK 0, FT_OPEN_BY_SERIAL_NUMBER 1, FT_DEVICE_2232H 6,
// FT_PURGE_RX 1, FT_PURGE_TX 2). On a multi-port device D2XX appends the channel letter to the
// serial number, so channel A of serial "X" is opened as "XA".
#include <windows.h>

#include <cstring>
#include <mutex>
#include <string>

#include "ftdi_io.h"

namespace perir {

namespace {

typedef void *FT_HANDLE;
typedef ULONG FT_STATUS;
constexpr FT_STATUS FT_OK = 0;
constexpr DWORD FT_OPEN_BY_SERIAL_NUMBER = 1;
constexpr DWORD FT_DEVICE_2232H = 6;
constexpr DWORD FT_PURGE_RX = 1;
constexpr DWORD FT_PURGE_TX = 2;
constexpr UCHAR FT_BITMODE_RESET = 0x00;
constexpr DWORD kReadTimeoutMs = 20;
constexpr DWORD kWriteTimeoutMs = 1000;

struct D2xx {
    FT_STATUS(WINAPI *CreateDeviceInfoList)(LPDWORD);
    FT_STATUS(WINAPI *GetDeviceInfoDetail)(DWORD, LPDWORD, LPDWORD, LPDWORD, LPDWORD, PCHAR, PCHAR, FT_HANDLE *);
    FT_STATUS(WINAPI *OpenEx)(PVOID, DWORD, FT_HANDLE *);
    FT_STATUS(WINAPI *Close)(FT_HANDLE);
    FT_STATUS(WINAPI *Read)(FT_HANDLE, LPVOID, DWORD, LPDWORD);
    FT_STATUS(WINAPI *Write)(FT_HANDLE, LPVOID, DWORD, LPDWORD);
    FT_STATUS(WINAPI *SetTimeouts)(FT_HANDLE, DWORD, DWORD);
    FT_STATUS(WINAPI *GetQueueStatus)(FT_HANDLE, LPDWORD);
    FT_STATUS(WINAPI *Purge)(FT_HANDLE, DWORD);
    FT_STATUS(WINAPI *SetLatencyTimer)(FT_HANDLE, UCHAR);
    FT_STATUS(WINAPI *SetUSBParameters)(FT_HANDLE, DWORD, DWORD);
    FT_STATUS(WINAPI *SetBitMode)(FT_HANDLE, UCHAR, UCHAR);
};

template <typename T>
bool bind(HMODULE m, const char *name, T *fn)
{
    *fn = reinterpret_cast<T>(reinterpret_cast<void *>(GetProcAddress(m, name)));
    return *fn != nullptr;
}

// ftd2xx.dll from the system (installed by FTDI's driver package), loaded once
const D2xx *d2xx()
{
    static std::once_flag once;
    static D2xx api;
    static bool ok = false;
    std::call_once(once, [] {
        HMODULE m = LoadLibraryW(L"ftd2xx.dll");
        if (!m)
            return;
        ok = bind(m, "FT_CreateDeviceInfoList", &api.CreateDeviceInfoList) &&
             bind(m, "FT_GetDeviceInfoDetail", &api.GetDeviceInfoDetail) &&
             bind(m, "FT_OpenEx", &api.OpenEx) && bind(m, "FT_Close", &api.Close) &&
             bind(m, "FT_Read", &api.Read) && bind(m, "FT_Write", &api.Write) &&
             bind(m, "FT_SetTimeouts", &api.SetTimeouts) && bind(m, "FT_GetQueueStatus", &api.GetQueueStatus) &&
             bind(m, "FT_Purge", &api.Purge) && bind(m, "FT_SetLatencyTimer", &api.SetLatencyTimer) &&
             bind(m, "FT_SetUSBParameters", &api.SetUSBParameters) && bind(m, "FT_SetBitMode", &api.SetBitMode);
    });
    return ok ? &api : nullptr;
}

class D2xxIo : public FtdiIo {
public:
    D2xxIo(const D2xx *api, FT_HANDLE h) : api_(api), h_(h) {}
    ~D2xxIo() override { api_->Close(h_); }

    // the timeouts are fixed at open (kReadTimeoutMs, kWriteTimeoutMs): FT_SetTimeouts
    // covers both directions, and the reader and writer run on different threads
    perir_status read(uint8_t *buf, size_t cap, unsigned timeout_ms, size_t *got) override
    {
        (void)timeout_ms;
        *got = 0;
        DWORD q = 0;
        if (api_->GetQueueStatus(h_, &q) != FT_OK)
            return PERIR_E_IO;
        // nothing queued: wait for one byte (up to the read timeout), else take what is there
        DWORD want = q ? (DWORD)(q < cap ? q : cap) : 1;
        DWORD n = 0;
        if (api_->Read(h_, buf, want, &n) != FT_OK)
            return PERIR_E_IO;
        *got = n;
        return PERIR_OK;
    }

    perir_status write(const uint8_t *buf, size_t len, unsigned timeout_ms) override
    {
        (void)timeout_ms;
        DWORD n = 0;
        if (api_->Write(h_, const_cast<uint8_t *>(buf), (DWORD)len, &n) != FT_OK)
            return PERIR_E_IO;
        return n == len ? PERIR_OK : PERIR_E_TIMEOUT;
    }

    perir_status purge() override
    {
        return api_->Purge(h_, FT_PURGE_RX | FT_PURGE_TX) == FT_OK ? PERIR_OK : PERIR_E_IO;
    }

private:
    const D2xx *api_;
    FT_HANDLE h_;
};

} // namespace

perir_status ftdi_enumerate(std::vector<FtdiDeviceInfo> &out)
{
    const D2xx *api = d2xx();
    if (!api)
        return PERIR_OK;     // no FTDI driver installed: no USB devices
    DWORD n = 0;
    if (api->CreateDeviceInfoList(&n) != FT_OK)
        return PERIR_E_IO;
    for (DWORD i = 0; i < n; i++) {
        DWORD flags = 0, type = 0, id = 0, loc = 0;
        char serial[17] = {}, desc[65] = {};
        FT_HANDLE h = nullptr;
        if (api->GetDeviceInfoDetail(i, &flags, &type, &id, &loc, serial, desc, &h) != FT_OK)
            continue;
        // FT2232H devices only; the D2XX driver itself selects the VID/PID it binds to, and the
        // guide does not document the encoding of the ID word, so it is not decoded here
        (void)id;
        if (type != FT_DEVICE_2232H)
            continue;
        size_t len = strnlen(serial, 16);
        if (len < 2 || serial[len - 1] != 'A')
            continue;        // channel A only
        out.push_back({std::string(serial, len - 1), desc});
    }
    return PERIR_OK;
}

perir_status ftdi_open(const std::string &serial, std::unique_ptr<FtdiIo> *out, FtdiDeviceInfo *info)
{
    const D2xx *api = d2xx();
    if (!api)
        return PERIR_E_NO_DEVICE;
    std::string s = serial;
    if (s.empty()) {
        std::vector<FtdiDeviceInfo> all;
        ftdi_enumerate(all);
        if (all.empty())
            return PERIR_E_NO_DEVICE;
        s = all[0].serial;
        *info = all[0];
    } else {
        info->serial = s;
        info->description = "FT2232HL channel A";
    }
    std::string chan = s + "A";
    FT_HANDLE h = nullptr;
    if (api->OpenEx(const_cast<char *>(chan.c_str()), FT_OPEN_BY_SERIAL_NUMBER, &h) != FT_OK)
        return PERIR_E_NO_DEVICE;
    if (api->SetBitMode(h, 0xFF, FT_BITMODE_RESET) != FT_OK || api->SetLatencyTimer(h, kLatencyMs) != FT_OK ||
        api->SetUSBParameters(h, 65536, 65536) != FT_OK || api->SetTimeouts(h, kReadTimeoutMs, kWriteTimeoutMs) != FT_OK ||
        api->Purge(h, FT_PURGE_RX | FT_PURGE_TX) != FT_OK) {
        api->Close(h);
        return PERIR_E_IO;
    }
    *out = std::make_unique<D2xxIo>(api, h);
    return PERIR_OK;
}

} // namespace perir
