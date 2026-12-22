#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
"""Record N complex samples from a PeriR board with the `perir` ctypes binding (libperir directly).

Same capture as examples/soapy/record.py without SoapySDR. The file holds raw interleaved I/Q in
the stream format: CS16 (int16, full scale 32768) or CF32 (float32, full scale 1.0). Every read
uses a timeout; a sample-index gap (DISCONT flag, `dropped_total`) is reported as an overflow.

    PYTHONPATH=python python3 examples/python/perir_capture.py --uri usb --rate 1e6 \
        --freq 100e6 --gain 30 --count 1000000 --format CS16 capture.cs16

libperir is found through PERIR_LIBRARY, next to the package, or the system search path
(python/perir/_lib.py). Designed-for: not run on hardware.
"""
import argparse
import sys

import perir

FORMATS = {"CS16": perir.CS16, "CF32": perir.CF32}
READ_SAMPLES = 16384


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("output", help="output file (raw interleaved I/Q)")
    p.add_argument("--uri", default="usb", help='"usb", "pcie", "usb:<serial>" or "pcie:<index>"')
    p.add_argument("--rate", type=float, default=1e6, help="sample rate in S/s (PCIe needs >= 2.0833e6)")
    p.add_argument("--freq", type=float, default=100e6, help="RX centre frequency in Hz")
    p.add_argument("--gain", type=float, default=None, help="RX gain in dB (default: slow AGC)")
    p.add_argument("--count", type=int, default=1_000_000, help="number of samples to record")
    p.add_argument("--format", choices=sorted(FORMATS), default="CS16", help="stream and file format")
    p.add_argument("--timeout-us", type=int, default=1_000_000, help="read timeout in microseconds")
    p.add_argument("--max-timeouts", type=int, default=5, help="consecutive empty timeouts before giving up")
    a = p.parse_args()

    with perir.Device(a.uri) as dev:
        dev.acquire()
        dev.rf_init()
        rate = dev.set_sample_rate(perir.RX, a.rate)
        dev.set_frequency(perir.RX, a.freq)
        if a.gain is None:
            dev.set_gain_mode(perir.GAIN_AGC_SLOW)
        else:
            dev.set_gain_mode(perir.GAIN_MANUAL)
            dev.set_gain(perir.RX, a.gain)
        print(f"rate {rate:.0f} S/s, freq {dev.get_frequency(perir.RX):.0f} Hz, "
              f"gain {dev.get_gain(perir.RX):.1f} dB", file=sys.stderr)

        got_total = overflows = timeouts = 0
        dropped_seen = 0
        with dev.stream(perir.RX, FORMATS[a.format]) as rx, open(a.output, "wb") as f:
            while got_total < a.count:
                try:
                    data, meta = rx.read(min(READ_SAMPLES, a.count - got_total), timeout_us=a.timeout_us)
                except perir.PerirError as e:
                    if e.name != "PERIR_E_TIMEOUT":
                        raise
                    timeouts += 1
                    print(f"timeout ({timeouts}/{a.max_timeouts}) after {got_total} samples", file=sys.stderr)
                    if timeouts >= a.max_timeouts:
                        print("giving up: no samples", file=sys.stderr)
                        return 1
                    continue
                timeouts = 0
                if meta["flags"] & perir.FLAG_DISCONT or meta["dropped_total"] != dropped_seen:
                    overflows += 1
                    print(f"overflow at sample {got_total}: {meta['dropped_total'] - dropped_seen} "
                          f"sample(s) lost", file=sys.stderr)
                    dropped_seen = meta["dropped_total"]
                f.write(data)
                got_total += len(data) // (4 if a.format == "CS16" else 8)
            state = rx.state()

        st = dev.status()
        print(f"recorded {got_total} {a.format} samples to {a.output}, {overflows} overflow(s), "
              f"stream dropped {state['dropped']}, device RX_DROPPED {st['rx_dropped']}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
