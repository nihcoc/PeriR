# SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
"""Python binding for libperir, the PeriR host library (docs/host-api.md).

A thin ctypes layer over the C ABI: no RF, transport or register logic lives here (AGENTS.md
rule 12). Errors raise PerirError carrying the C error name. Thread safety follows the C
library: a Device is safe for control calls from several threads; a Stream is not (one reader
thread, one writer thread).

    import perir
    for info in perir.enumerate():
        print(info["uri"], info["description"])
    with perir.Device("usb") as dev:
        dev.acquire()
        dev.rf_init()
        dev.set_sample_rate(perir.RX, 1e6)
        with dev.stream(perir.RX, perir.CF32) as rx:
            data, meta = rx.read(4096, timeout_us=1_000_000)
"""
import ctypes
from typing import Dict, List, Optional, Tuple

from . import _lib
from . import _regs as regs  # noqa: F401  (generated register/protocol constants)

__all__ = ["PerirError", "Device", "Stream", "enumerate", "RX", "TX", "CS8", "CS16", "CF32",
           "TRANSPORT_PCIE", "TRANSPORT_USB", "GAIN_MANUAL", "GAIN_AGC_FAST", "GAIN_AGC_SLOW",
           "GAIN_AGC_HYBRID", "regs"]

RX, TX = 1, 2
CS8, CS16, CF32 = 1, 2, 3
TRANSPORT_PCIE, TRANSPORT_USB = 1, 2
GAIN_MANUAL, GAIN_AGC_FAST, GAIN_AGC_SLOW, GAIN_AGC_HYBRID = 0, 1, 2, 3
FLAG_DISCONT, FLAG_FIRST, FLAG_LAST, FLAG_PARTIAL = 0x1, 0x2, 0x4, 0x8
END_BURST = FLAG_LAST

_ERROR_NAMES = {0: "PERIR_OK", -1: "PERIR_E_UNSUPPORTED", -2: "PERIR_E_RANGE", -3: "PERIR_E_BUSY",
                -4: "PERIR_E_NOT_OWNER", -5: "PERIR_E_TIMEOUT", -6: "PERIR_E_IO", -7: "PERIR_E_PROTOCOL",
                -8: "PERIR_E_VERSION", -9: "PERIR_E_OVERFLOW", -10: "PERIR_E_UNDERRUN",
                -11: "PERIR_E_NO_DEVICE", -12: "PERIR_E_STATE"}
_SAMPLE_BYTES = {CS8: 2, CS16: 4, CF32: 8}

_L = None


def _lib_handle():
    global _L
    if _L is None:
        _L = _lib.load()
    return _L


class PerirError(Exception):
    """A libperir call failed. `code` is the perir_status value, `name` its C name."""

    def __init__(self, code: int, where: str):
        self.code = code
        self.name = _ERROR_NAMES.get(code, "PERIR_E_UNKNOWN")
        msg = _lib_handle().perir_strerror(code).decode(errors="replace")
        super().__init__(f"{where}: {msg}")


def _check(code: int, where: str) -> None:
    if code != 0:
        raise PerirError(code, where)


def _struct_dict(s) -> Dict:
    return {name: getattr(s, name) for name, _ in s._fields_}


def enumerate() -> List[Dict]:  # noqa: A001  (mirrors perir_enumerate)
    """All PeriR devices on every transport, as dicts (transport, uri, description, serial)."""
    L = _lib_handle()
    count = ctypes.c_size_t(0)
    _check(L.perir_enumerate(None, 0, ctypes.byref(count)), "perir_enumerate")
    n = count.value
    arr = (_lib.DeviceInfo * max(n, 1))()
    _check(L.perir_enumerate(arr, n, ctypes.byref(count)), "perir_enumerate")
    out = []
    for i in range(min(n, count.value)):
        d = _struct_dict(arr[i])
        for k in ("uri", "description", "serial"):
            d[k] = d[k].decode(errors="replace")
        out.append(d)
    return out


class Device:
    """One opened PeriR device ("pcie:0", "usb:<serial>", or "usb"/"pcie" for the first)."""

    def __init__(self, uri: str = "usb"):
        self._L = _lib_handle()
        self._h = ctypes.c_void_p()
        _check(self._L.perir_open(uri.encode(), ctypes.byref(self._h)), f"perir_open({uri!r})")

    def close(self) -> None:
        if self._h:
            self._L.perir_close(self._h)
            self._h = ctypes.c_void_p()

    def __enter__(self) -> "Device":
        return self

    def __exit__(self, *exc) -> None:
        self.close()

    def caps(self) -> Dict:
        c = _lib.Caps()
        _check(self._L.perir_get_caps(self._h, ctypes.byref(c)), "perir_get_caps")
        return _struct_dict(c)

    def acquire(self, force: bool = False) -> None:
        _check(self._L.perir_acquire(self._h, int(force)), "perir_acquire")

    def release(self) -> None:
        _check(self._L.perir_release(self._h), "perir_release")

    def owner(self) -> Tuple[bool, int]:
        me, t = ctypes.c_int(), ctypes.c_int()
        _check(self._L.perir_get_owner(self._h, ctypes.byref(me), ctypes.byref(t)), "perir_get_owner")
        return bool(me.value), t.value

    def rf_init(self) -> None:
        _check(self._L.perir_rf_init(self._h), "perir_rf_init")

    def _get(self, fn, d: int, where: str) -> float:
        v = ctypes.c_double()
        _check(fn(self._h, d, ctypes.byref(v)), where)
        return v.value

    def _set(self, fn, d: int, value: float, where: str) -> float:
        v = ctypes.c_double()
        _check(fn(self._h, d, float(value), ctypes.byref(v)), where)
        return v.value

    def set_frequency(self, d: int, hz: float) -> None:
        _check(self._L.perir_set_frequency(self._h, d, float(hz)), "perir_set_frequency")

    def get_frequency(self, d: int) -> float:
        return self._get(self._L.perir_get_frequency, d, "perir_get_frequency")

    def set_sample_rate(self, d: int, sps: float) -> float:
        """Returns the applied host-visible rate."""
        return self._set(self._L.perir_set_sample_rate, d, sps, "perir_set_sample_rate")

    def get_sample_rate(self, d: int) -> float:
        return self._get(self._L.perir_get_sample_rate, d, "perir_get_sample_rate")

    def set_bandwidth(self, d: int, hz: float) -> float:
        return self._set(self._L.perir_set_bandwidth, d, hz, "perir_set_bandwidth")

    def get_bandwidth(self, d: int) -> float:
        return self._get(self._L.perir_get_bandwidth, d, "perir_get_bandwidth")

    def set_gain(self, d: int, db: float) -> float:
        """Raises PerirError above get_gain_range(); the RX maximum depends on the frequency."""
        return self._set(self._L.perir_set_gain, d, db, "perir_set_gain")

    def get_gain(self, d: int) -> float:
        return self._get(self._L.perir_get_gain, d, "perir_get_gain")

    def get_gain_range(self, d: int) -> Tuple[float, float, float]:
        """(min, max, step) in dB, for RX at the current RX frequency."""
        lo, hi, st = ctypes.c_double(), ctypes.c_double(), ctypes.c_double()
        _check(self._L.perir_get_gain_range(self._h, d, ctypes.byref(lo), ctypes.byref(hi), ctypes.byref(st)),
               "perir_get_gain_range")
        return lo.value, hi.value, st.value

    def set_gain_mode(self, mode: int) -> None:
        _check(self._L.perir_set_gain_mode(self._h, int(mode)), "perir_set_gain_mode")

    def get_gain_mode(self) -> int:
        v = ctypes.c_int()
        _check(self._L.perir_get_gain_mode(self._h, ctypes.byref(v)), "perir_get_gain_mode")
        return v.value

    def gain_update(self) -> None:
        """GAIN_AGC_HYBRID only: allow one gain change now; the gain moves only on this call."""
        _check(self._L.perir_gain_update(self._h), "perir_gain_update")

    def status(self) -> Dict:
        s = _lib.DevStatus()
        _check(self._L.perir_get_status(self._h, ctypes.byref(s)), "perir_get_status")
        return _struct_dict(s)

    def reg_read(self, addr: int) -> int:
        v = ctypes.c_uint32()
        _check(self._L.perir_reg_read(self._h, addr, ctypes.byref(v)), f"perir_reg_read(0x{addr:05X})")
        return v.value

    def reg_write(self, addr: int, value: int) -> None:
        _check(self._L.perir_reg_write(self._h, addr, value), f"perir_reg_write(0x{addr:05X})")

    def stream(self, d: int, fmt: int = CF32, sample_rate: float = 0.0) -> "Stream":
        """Opens a stream (sample_rate 0 = the current device rate) and starts it in `with`."""
        return Stream(self, d, fmt, sample_rate)


class Stream:
    """One RX or TX stream. Use one thread per stream. `with` starts and stops it."""

    def __init__(self, dev: Device, d: int, fmt: int, sample_rate: float):
        self._dev = dev
        self._L = dev._L
        self.direction = d
        self.format = fmt
        self._h = ctypes.c_void_p()
        _check(self._L.perir_stream_open(dev._h, d, fmt, float(sample_rate), ctypes.byref(self._h)),
               "perir_stream_open")

    def start(self) -> None:
        _check(self._L.perir_stream_start(self._h), "perir_stream_start")

    def stop(self) -> None:
        _check(self._L.perir_stream_stop(self._h), "perir_stream_stop")

    def close(self) -> None:
        if self._h:
            self._L.perir_stream_close(self._h)
            self._h = ctypes.c_void_p()

    def __enter__(self) -> "Stream":
        self.start()
        return self

    def __exit__(self, *exc) -> None:
        try:
            self.stop()
        finally:
            self.close()

    def read(self, nsamples: int, timeout_us: int = 100_000) -> Tuple[bytearray, Dict]:
        """Reads up to nsamples. Returns (raw interleaved samples in the stream format, meta).
        A timeout with some samples returns them; with none it raises PERIR_E_TIMEOUT."""
        sb = _SAMPLE_BYTES[self.format]
        buf = bytearray(nsamples * sb)
        cbuf = (ctypes.c_char * len(buf)).from_buffer(buf) if buf else None
        got = ctypes.c_size_t(0)
        meta = _lib.StreamMeta()
        r = self._L.perir_stream_read(self._h, cbuf, nsamples, ctypes.byref(got), int(timeout_us),
                                      ctypes.byref(meta))
        if r != 0 and not (r == -5 and got.value):
            raise PerirError(r, "perir_stream_read")
        del cbuf
        return buf[: got.value * sb], _struct_dict(meta)

    def read_numpy(self, nsamples: int, timeout_us: int = 100_000):
        """As read(), as a NumPy array (complex64 for CF32, int16/int8 pairs otherwise)."""
        import numpy as np
        raw, meta = self.read(nsamples, timeout_us)
        dt = {CF32: np.complex64, CS16: np.int16, CS8: np.int8}[self.format]
        return np.frombuffer(bytes(raw), dtype=dt), meta

    def write(self, data, timeout_us: int = 100_000, end_burst: bool = False) -> int:
        """Writes interleaved samples (any bytes-like object in the stream format). Returns the
        number of samples queued; a timeout with some queued returns that count."""
        mv = memoryview(data).cast("B")
        sb = _SAMPLE_BYTES[self.format]
        if len(mv) % sb:
            raise ValueError(f"data length {len(mv)} is not a multiple of {sb} bytes")
        n = len(mv) // sb
        cbuf = (ctypes.c_char * len(mv)).from_buffer_copy(mv) if n else None
        put = ctypes.c_size_t(0)
        r = self._L.perir_stream_write(self._h, cbuf, n, ctypes.byref(put), int(timeout_us),
                                       END_BURST if end_burst else 0)
        if r != 0 and not (r == -5 and put.value):
            raise PerirError(r, "perir_stream_write")
        return put.value

    def state(self) -> Dict:
        s = _lib.StreamState()
        _check(self._L.perir_stream_status(self._h, ctypes.byref(s)), "perir_stream_status")
        return _struct_dict(s)


def api_version() -> Optional[int]:
    """PERIR_API_VERSION of the loaded library."""
    return _lib_handle().perir_api_version()
