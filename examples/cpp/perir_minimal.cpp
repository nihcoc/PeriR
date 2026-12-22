// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// The smallest C++ client of libperir (host/library/include/perir.h): open the first device,
// acquire it, initialise the AD9364, set the RX rate and frequency, read one buffer from an RX
// stream, print the device status and close. Designed-for: not run on hardware.
//
//     perir_minimal [uri] [rate_sps] [freq_hz]      (defaults: usb, 1e6, 100e6)

#include <perir.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

static bool ok(perir_status s, const char *what)
{
    if (s == PERIR_OK)
        return true;
    std::fprintf(stderr, "%s: %s (%d)\n", what, perir_strerror(s), static_cast<int>(s));
    return false;
}

int main(int argc, char **argv)
{
    const char *uri = argc > 1 ? argv[1] : "usb";
    const double rate = argc > 2 ? std::atof(argv[2]) : 1e6;
    const double freq = argc > 3 ? std::atof(argv[3]) : 100e6;

    perir_device *dev = nullptr;
    if (!ok(perir_open(uri, &dev), "perir_open"))
        return 1;

    int rc = 1;
    perir_stream *rx = nullptr;
    double applied = 0.0;
    if (ok(perir_acquire(dev, 0), "perir_acquire") && ok(perir_rf_init(dev), "perir_rf_init") &&
        ok(perir_set_sample_rate(dev, PERIR_DIR_RX, rate, &applied), "perir_set_sample_rate") &&
        ok(perir_set_frequency(dev, PERIR_DIR_RX, freq), "perir_set_frequency") &&
        ok(perir_stream_open(dev, PERIR_DIR_RX, PERIR_FMT_CS16, applied, &rx), "perir_stream_open") &&
        ok(perir_stream_start(rx), "perir_stream_start")) {
        std::vector<int16_t> buf(2 * 4096);  // interleaved I/Q, CS16
        size_t got = 0;
        perir_stream_meta meta{};
        perir_status s = perir_stream_read(rx, buf.data(), buf.size() / 2, &got, 1000000, &meta);
        if (s == PERIR_OK || (s == PERIR_E_TIMEOUT && got > 0)) {
            double power = 0.0;
            for (size_t i = 0; i < 2 * got; ++i)
                power += static_cast<double>(buf[i]) * buf[i];
            power /= (got ? got : 1) * 32768.0 * 32768.0;
            std::printf("read %zu samples at %.0f S/s, first index %llu, flags 0x%x, %.1f dBFS\n", got,
                        applied, static_cast<unsigned long long>(meta.sample_index), meta.flags,
                        10.0 * std::log10(power + 1e-20));
            rc = 0;
        } else {
            ok(s, "perir_stream_read");
        }
        perir_stream_stop(rx);
    }
    if (rx)
        perir_stream_close(rx);

    perir_dev_status st{};
    if (ok(perir_get_status(dev, &st), "perir_get_status"))
        std::printf("status 0x%08x, owner %d (me %d), rf_initialised %d, rx_dropped %llu\n", st.status_bits,
                    st.owner_transport, st.owner_is_me, st.rf_initialised,
                    static_cast<unsigned long long>(st.rx_dropped));
    perir_close(dev);  // releases ownership
    return rc;
}
