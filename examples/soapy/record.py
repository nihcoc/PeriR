#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
"""Record N complex samples from a PeriR board through SoapySDR (SoapyPeriR, driver key `perir`).

The file holds raw interleaved I/Q in the chosen stream format: CS16 (int16 I, int16 Q, full scale
32768, the native format) or CF32 (float32 I, float32 Q, full scale 1.0). Every readStream call
uses a timeout; a timeout with no data counts towards --max-timeouts, an overflow (samples lost
before the host read them) is reported with its position and recording continues.

    python3 record.py --args driver=perir,transport=usb --rate 1e6 --freq 100e6 --gain 30 \
        --count 1000000 --format CS16 capture.cs16

Designed-for: not run on hardware.
"""
import argparse
import sys

import numpy as np
import SoapySDR
from SoapySDR import SOAPY_SDR_RX, SOAPY_SDR_CS16, SOAPY_SDR_CF32, SOAPY_SDR_TIMEOUT, SOAPY_SDR_OVERFLOW

FORMATS = {"CS16": (SOAPY_SDR_CS16, np.int16), "CF32": (SOAPY_SDR_CF32, np.float32)}


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("output", help="output file (raw interleaved I/Q)")
    p.add_argument("--args", default="driver=perir", help="SoapySDR device arguments")
    p.add_argument("--rate", type=float, default=1e6, help="sample rate in S/s (PCIe needs >= 2.0833e6)")
    p.add_argument("--freq", type=float, default=100e6, help="RX centre frequency in Hz")
    p.add_argument("--gain", type=float, default=None, help="RX gain in dB (default: AGC)")
    p.add_argument("--bw", type=float, default=None, help="RX analogue bandwidth in Hz (default: driver's)")
    p.add_argument("--count", type=int, default=1_000_000, help="number of samples to record")
    p.add_argument("--format", choices=sorted(FORMATS), default="CS16", help="stream and file format")
    p.add_argument("--timeout-us", type=int, default=1_000_000, help="readStream timeout in microseconds")
    p.add_argument("--max-timeouts", type=int, default=5, help="consecutive empty timeouts before giving up")
    a = p.parse_args()

    soapy_fmt, dtype = FORMATS[a.format]
    sdr = SoapySDR.Device(a.args)
    print(f"device: {sdr.getHardwareKey()} ({sdr.getDriverKey()})", file=sys.stderr)

    sdr.setSampleRate(SOAPY_SDR_RX, 0, a.rate)
    if a.bw is not None:
        sdr.setBandwidth(SOAPY_SDR_RX, 0, a.bw)
    sdr.setFrequency(SOAPY_SDR_RX, 0, a.freq)
    if a.gain is None:
        sdr.setGainMode(SOAPY_SDR_RX, 0, True)
    else:
        sdr.setGainMode(SOAPY_SDR_RX, 0, False)
        sdr.setGain(SOAPY_SDR_RX, 0, a.gain)
    print(f"rate {sdr.getSampleRate(SOAPY_SDR_RX, 0):.0f} S/s, freq {sdr.getFrequency(SOAPY_SDR_RX, 0):.0f} Hz, "
          f"gain {sdr.getGain(SOAPY_SDR_RX, 0):.1f} dB", file=sys.stderr)

    rx = sdr.setupStream(SOAPY_SDR_RX, soapy_fmt, [0])
    mtu = sdr.getStreamMTU(rx)
    buf = np.empty(2 * mtu, dtype=dtype)  # interleaved I/Q
    got_total = overflows = timeouts = 0
    sdr.activateStream(rx)
    try:
        with open(a.output, "wb") as f:
            while got_total < a.count:
                n = min(mtu, a.count - got_total)
                sr = sdr.readStream(rx, [buf], n, timeoutUs=a.timeout_us)
                if sr.ret == SOAPY_SDR_TIMEOUT:
                    timeouts += 1
                    print(f"timeout ({timeouts}/{a.max_timeouts}) after {got_total} samples", file=sys.stderr)
                    if timeouts >= a.max_timeouts:
                        print("giving up: no samples", file=sys.stderr)
                        return 1
                    continue
                if sr.ret == SOAPY_SDR_OVERFLOW:
                    overflows += 1
                    print(f"overflow at sample {got_total} (samples lost)", file=sys.stderr)
                    continue
                if sr.ret < 0:
                    print(f"readStream error: {SoapySDR.errToStr(sr.ret)}", file=sys.stderr)
                    return 1
                timeouts = 0
                buf[: 2 * sr.ret].tofile(f)
                got_total += sr.ret
    finally:
        sdr.deactivateStream(rx)
        sdr.closeStream(rx)

    print(f"recorded {got_total} {a.format} samples to {a.output}, {overflows} overflow(s)", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
