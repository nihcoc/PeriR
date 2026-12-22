#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
"""Transmit one complex tone burst from a PeriR board through SoapySDR (SoapyPeriR, driver key `perir`).

The burst is --duration seconds of exp(j*2*pi*tone*t) at --amplitude (0..1 of full scale), sent in
MTU-sized writeStream calls; the last call carries SOAPY_SDR_END_BURST. writeStream blocks up to
the timeout for buffer space; a write that queues nothing within the timeout ends the run.
Underflows reported by readStreamStatus are printed after the burst.

    python3 tx_tone.py --args driver=perir,transport=usb --rate 1e6 --freq 433.92e6 \
        --tone 100e3 --gain 50 --duration 0.5

Transmit only into a load or antenna you are licensed to use. Designed-for: not run on hardware.
"""
import argparse
import sys

import numpy as np
import SoapySDR
from SoapySDR import SOAPY_SDR_TX, SOAPY_SDR_CF32, SOAPY_SDR_END_BURST, SOAPY_SDR_TIMEOUT


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--args", default="driver=perir", help="SoapySDR device arguments")
    p.add_argument("--rate", type=float, default=1e6, help="sample rate in S/s (PCIe needs >= 2.0833e6)")
    p.add_argument("--freq", type=float, default=433.92e6, help="TX centre frequency in Hz")
    p.add_argument("--tone", type=float, default=100e3, help="tone offset from the centre in Hz")
    p.add_argument("--gain", type=float, default=40.0, help="TX gain in dB (89.75 dB - attenuation)")
    p.add_argument("--amplitude", type=float, default=0.5, help="tone amplitude, 0..1 of full scale")
    p.add_argument("--duration", type=float, default=0.5, help="burst length in seconds")
    p.add_argument("--timeout-us", type=int, default=1_000_000, help="writeStream timeout in microseconds")
    a = p.parse_args()

    sdr = SoapySDR.Device(a.args)
    sdr.setSampleRate(SOAPY_SDR_TX, 0, a.rate)
    sdr.setFrequency(SOAPY_SDR_TX, 0, a.freq)
    sdr.setGain(SOAPY_SDR_TX, 0, a.gain)
    rate = sdr.getSampleRate(SOAPY_SDR_TX, 0)
    print(f"rate {rate:.0f} S/s, freq {sdr.getFrequency(SOAPY_SDR_TX, 0):.0f} Hz, "
          f"gain {sdr.getGain(SOAPY_SDR_TX, 0):.2f} dB", file=sys.stderr)

    total = int(round(a.duration * rate))
    t = np.arange(total) / rate
    burst = (a.amplitude * np.exp(2j * np.pi * a.tone * t)).astype(np.complex64)

    tx = sdr.setupStream(SOAPY_SDR_TX, SOAPY_SDR_CF32, [0])
    mtu = sdr.getStreamMTU(tx)
    sent = 0
    sdr.activateStream(tx)
    try:
        while sent < total:
            n = min(mtu, total - sent)
            flags = SOAPY_SDR_END_BURST if sent + n == total else 0
            sr = sdr.writeStream(tx, [burst[sent:sent + n]], n, flags, timeoutUs=a.timeout_us)
            if sr.ret == SOAPY_SDR_TIMEOUT:
                print(f"writeStream timeout after {sent} samples", file=sys.stderr)
                return 1
            if sr.ret < 0:
                print(f"writeStream error: {SoapySDR.errToStr(sr.ret)}", file=sys.stderr)
                return 1
            sent += sr.ret
        # stream events (underflow) the driver reports after the burst
        for _ in range(16):
            st = sdr.readStreamStatus(tx, timeoutUs=100_000)
            if st.ret == SOAPY_SDR_TIMEOUT or st.ret == SoapySDR.SOAPY_SDR_NOT_SUPPORTED:
                break
            print(f"stream status: {SoapySDR.errToStr(st.ret)}", file=sys.stderr)
            if st.ret >= 0:
                break
    finally:
        sdr.deactivateStream(tx)  # waits for the burst to leave (libperir stop semantics)
        sdr.closeStream(tx)

    print(f"sent {sent} samples ({sent / rate:.3f} s) ending with END_BURST", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
