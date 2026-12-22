# SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
"""ctypes declarations of the libperir C ABI (host/library/include/perir.h).

The shared library is looked up in this order: the PERIR_LIBRARY environment variable (a full
path), next to this package, then the system search path (libperir.so / perir.dll). On Windows,
PERIR_DLL_DIR (or the package folder) is added with os.add_dll_directory() so perir.dll is found
(Python 3.8+ no longer searches PATH for DLL dependencies). ftd2xx.dll is loaded later by
perir.dll itself, from FTDI's driver installation.
"""
import ctypes
import ctypes.util
import os
import sys

c_status = ctypes.c_int32


class DeviceInfo(ctypes.Structure):
    _fields_ = [("transport", ctypes.c_int), ("uri", ctypes.c_char * 128),
                ("description", ctypes.c_char * 128), ("serial", ctypes.c_char * 64),
                ("fpga_version", ctypes.c_uint32)]


class Caps(ctypes.Structure):
    _fields_ = [("transport", ctypes.c_int), ("caps_bits", ctypes.c_uint32),
                ("rx_rate_min", ctypes.c_double), ("rx_rate_max", ctypes.c_double),
                ("tx_rate_min", ctypes.c_double), ("tx_rate_max", ctypes.c_double),
                ("rx_freq_min", ctypes.c_double), ("rx_freq_max", ctypes.c_double),
                ("tx_freq_min", ctypes.c_double), ("tx_freq_max", ctypes.c_double),
                ("bw_min", ctypes.c_double), ("bw_max", ctypes.c_double),
                ("formats", ctypes.c_uint32), ("native_format", ctypes.c_int),
                ("native_full_scale", ctypes.c_double), ("mtu_samples", ctypes.c_uint32),
                ("full_duplex", ctypes.c_uint32), ("direct_buffers", ctypes.c_uint32),
                ("has_time", ctypes.c_uint32), ("usb_budget_bytes_per_s", ctypes.c_double),
                ("usb_budget_free_bytes_per_s", ctypes.c_double)]


class DevStatus(ctypes.Structure):
    _fields_ = [("owner_transport", ctypes.c_int), ("owner_is_me", ctypes.c_int),
                ("status_bits", ctypes.c_uint32), ("rf_initialised", ctypes.c_int),
                ("rx_running", ctypes.c_int), ("tx_running", ctypes.c_int),
                ("rx_dropped", ctypes.c_uint64), ("tx_underrun", ctypes.c_uint64),
                ("rx_blocks", ctypes.c_uint32), ("tx_blocks", ctypes.c_uint32),
                ("tx_bad_blocks", ctypes.c_uint32), ("tx_seq_gaps", ctypes.c_uint32),
                ("irq_status", ctypes.c_uint32), ("usb_err_hcrc", ctypes.c_uint32),
                ("usb_err_pcrc", ctypes.c_uint32), ("usb_err_resync", ctypes.c_uint32),
                ("usb_err_timeout", ctypes.c_uint32), ("host_frames_bad", ctypes.c_uint64),
                ("host_rsp_stale", ctypes.c_uint64), ("dma_errors", ctypes.c_uint32)]


class StreamMeta(ctypes.Structure):
    _fields_ = [("flags", ctypes.c_uint32), ("sample_index", ctypes.c_uint64),
                ("dropped_total", ctypes.c_uint64)]


class StreamState(ctypes.Structure):
    _fields_ = [("running", ctypes.c_int), ("blocks", ctypes.c_uint64), ("samples", ctypes.c_uint64),
                ("dropped", ctypes.c_uint64), ("bad_blocks", ctypes.c_uint32),
                ("seq_gaps", ctypes.c_uint32), ("last_error", c_status)]


def _candidates():
    env = os.environ.get("PERIR_LIBRARY")
    if env:
        yield env
    here = os.path.dirname(os.path.abspath(__file__))
    names = ["perir.dll"] if sys.platform == "win32" else ["libperir.so", "libperir.so.0"]
    for n in names:
        yield os.path.join(here, n)
    found = ctypes.util.find_library("perir")
    if found:
        yield found
    yield from names


def load():
    """Load libperir and declare its functions. Raises OSError naming what was tried."""
    if sys.platform == "win32":
        for d in (os.environ.get("PERIR_DLL_DIR"), os.path.dirname(os.path.abspath(__file__))):
            if d and os.path.isdir(d):
                os.add_dll_directory(d)
    tried = []
    for path in _candidates():
        try:
            lib = ctypes.CDLL(path)
            break
        except OSError as e:
            tried.append(f"{path}: {e}")
    else:
        raise OSError("libperir not found (set PERIR_LIBRARY to its full path); tried:\n  " + "\n  ".join(tried))
    _declare(lib)
    return lib


def _declare(lib):
    P = ctypes.POINTER
    vp, dp, sp = ctypes.c_void_p, P(ctypes.c_double), P(ctypes.c_size_t)
    d = ctypes.c_double
    sig = {
        "perir_strerror": (ctypes.c_char_p, [c_status]),
        "perir_api_version": (ctypes.c_uint32, []),
        "perir_enumerate": (c_status, [P(DeviceInfo), ctypes.c_size_t, sp]),
        "perir_open": (c_status, [ctypes.c_char_p, P(vp)]),
        "perir_close": (c_status, [vp]),
        "perir_get_caps": (c_status, [vp, P(Caps)]),
        "perir_acquire": (c_status, [vp, ctypes.c_int]),
        "perir_release": (c_status, [vp]),
        "perir_get_owner": (c_status, [vp, P(ctypes.c_int), P(ctypes.c_int)]),
        "perir_rf_init": (c_status, [vp]),
        "perir_set_frequency": (c_status, [vp, ctypes.c_int, d]),
        "perir_get_frequency": (c_status, [vp, ctypes.c_int, dp]),
        "perir_set_sample_rate": (c_status, [vp, ctypes.c_int, d, dp]),
        "perir_get_sample_rate": (c_status, [vp, ctypes.c_int, dp]),
        "perir_set_bandwidth": (c_status, [vp, ctypes.c_int, d, dp]),
        "perir_get_bandwidth": (c_status, [vp, ctypes.c_int, dp]),
        "perir_set_gain": (c_status, [vp, ctypes.c_int, d, dp]),
        "perir_get_gain": (c_status, [vp, ctypes.c_int, dp]),
        "perir_get_gain_range": (c_status, [vp, ctypes.c_int, dp, dp, dp]),
        "perir_set_gain_mode": (c_status, [vp, ctypes.c_int]),
        "perir_get_gain_mode": (c_status, [vp, P(ctypes.c_int)]),
        "perir_gain_update": (c_status, [vp]),
        "perir_get_status": (c_status, [vp, P(DevStatus)]),
        "perir_reg_read": (c_status, [vp, ctypes.c_uint32, P(ctypes.c_uint32)]),
        "perir_reg_write": (c_status, [vp, ctypes.c_uint32, ctypes.c_uint32]),
        "perir_stream_open": (c_status, [vp, ctypes.c_int, ctypes.c_int, d, P(vp)]),
        "perir_stream_start": (c_status, [vp]),
        "perir_stream_stop": (c_status, [vp]),
        "perir_stream_close": (c_status, [vp]),
        "perir_stream_read": (c_status, [vp, vp, ctypes.c_size_t, sp, ctypes.c_int64, P(StreamMeta)]),
        "perir_stream_write": (c_status, [vp, vp, ctypes.c_size_t, sp, ctypes.c_int64, ctypes.c_uint32]),
        "perir_stream_status": (c_status, [vp, P(StreamState)]),
    }
    for name, (res, args) in sig.items():
        fn = getattr(lib, name)
        fn.restype = res
        fn.argtypes = args
