// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// perir: command-line tool on libperir (docs/architecture.md section 9). Every run opens the
// device, acquires it when the command changes something, acts and releases it again.
// libperir keeps no AD9364 state between runs and every RF call needs an initialised device,
// so each RF command initialises the AD9364 first: settings therefore do not carry over from
// one run to the next, and `set`, `rx capture` and `tx play` take any number of settings in
// the same run (for example `perir rx capture f.cs16 1M rate 2M freq rx 100M gain rx 30`).
// Over USB the tool starts at 1 MS/s, a rate the shared FT245 bus can carry.
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "perir.h"

namespace {

const char *kUsage =
    "usage: perir [-d URI] [--force] COMMAND ...\n"
    "  URI: pcie:N, usb:SERIAL, pcie or usb (first device); default: the first listed\n"
    "commands:\n"
    "  list                                 list PeriR devices\n"
    "  info                                 capabilities of the device\n"
    "  status                               owner, counters and error counters\n"
    "  reg read ADDR | reg write ADDR VALUE register window access (diagnostics)\n"
    "  rf init                              initialise the AD9364\n"
    "  set SETTING...                       apply settings (each RF command initialises the AD9364)\n"
    "  rx capture FILE NSAMPLES [cs16|cf32|cs8] [SETTING...]   record samples to a file\n"
    "  tx play FILE [cs16|cf32|cs8] [SETTING...]              transmit a file as one burst\n"
    "SETTING: freq rx|tx HZ | rate SPS | bw rx|tx HZ | gain rx|tx DB | gainmode manual|fast|slow|hybrid |\n"
    "         gainupdate N (hybrid: N gain changes, 10 ms apart; the gain moves only then)\n"
    "settings do not carry over between runs (libperir re-initialises the AD9364 each run)\n"
    "numbers accept suffixes k, M, G (e.g. 2.4G, 1M)\n";

struct Opts {
    std::string uri;
    bool force = false;
};

int fail(const char *what, perir_status r)
{
    std::fprintf(stderr, "perir: %s: %s\n", what, perir_strerror(r));
    return 1;
}

double num(const char *s)
{
    char *end = nullptr;
    double v = std::strtod(s, &end);
    bool ok = end != s && std::isfinite(v);
    if (ok && *end) {
        switch (*end++) {
        case 'k': case 'K': v *= 1e3; break;
        case 'M': v *= 1e6; break;
        case 'G': v *= 1e9; break;
        default: ok = false;
        }
        ok = ok && !*end;       // nothing after the suffix
    }
    if (!ok) {
        std::fprintf(stderr, "perir: bad number '%s'\n", s);
        std::exit(2);
    }
    return v;
}

// a register address or value: decimal, 0x hexadecimal or 0 octal, at most 32 bits
uint32_t reg_num(const char *s)
{
    char *end = nullptr;
    errno = 0;
    unsigned long long v = std::strtoull(s, &end, 0);
    if (*s < '0' || *s > '9' || *end || errno || v > 0xFFFFFFFFull) {
        std::fprintf(stderr, "perir: bad register number '%s'\n", s);
        std::exit(2);
    }
    return (uint32_t)v;
}

perir_dir dir_of(const char *s)
{
    if (!std::strcmp(s, "rx"))
        return PERIR_DIR_RX;
    if (!std::strcmp(s, "tx"))
        return PERIR_DIR_TX;
    std::fprintf(stderr, "perir: direction must be rx or tx\n");
    std::exit(2);
}

perir_format fmt_of(const char *s)
{
    if (!s || !std::strcmp(s, "cs16"))
        return PERIR_FMT_CS16;
    if (!std::strcmp(s, "cf32"))
        return PERIR_FMT_CF32;
    if (!std::strcmp(s, "cs8"))
        return PERIR_FMT_CS8;
    std::fprintf(stderr, "perir: format must be cs16, cf32 or cs8\n");
    std::exit(2);
}

size_t sample_bytes(perir_format f)
{
    return f == PERIR_FMT_CF32 ? 8 : f == PERIR_FMT_CS16 ? 4 : 2;
}

int cmd_list()
{
    size_t n = 0;
    perir_status r = perir_enumerate(nullptr, 0, &n);
    if (r)
        return fail("enumerate", r);
    std::vector<perir_device_info> d(n ? n : 1);
    r = perir_enumerate(d.data(), d.size(), &n);
    if (r)
        return fail("enumerate", r);
    if (!n)
        std::printf("no PeriR devices found\n");
    for (size_t i = 0; i < n && i < d.size(); i++)
        std::printf("%-20s %-40s serial %s\n", d[i].uri, d[i].description, d[i].serial);
    return 0;
}

// open (and acquire when needed); the caller closes
perir_device *open_dev(const Opts &o, bool own)
{
    std::string uri = o.uri;
    if (uri.empty()) {
        size_t n = 0;
        perir_device_info d{};
        if (perir_enumerate(&d, 1, &n) == PERIR_OK && n)
            uri = d.uri;
        else
            uri = "pcie:0";
    }
    perir_device *dev = nullptr;
    perir_status r = perir_open(uri.c_str(), &dev);
    if (r) {
        fail(("open " + uri).c_str(), r);
        return nullptr;
    }
    if (own) {
        r = perir_acquire(dev, o.force);
        if (r) {
            fail("acquire", r);
            perir_close(dev);
            return nullptr;
        }
    }
    return dev;
}

int cmd_info(const Opts &o)
{
    perir_device *dev = open_dev(o, false);
    if (!dev)
        return 1;
    perir_caps c{};
    perir_status r = perir_get_caps(dev, &c);
    if (!r) {
        std::printf("transport      %s\n", c.transport == PERIR_TRANSPORT_PCIE ? "PCIe" : "USB (FT2232HL)");
        std::printf("CAPS           0x%08X\n", c.caps_bits);
        std::printf("RX rate        %.3f .. %.3f MS/s\n", c.rx_rate_min / 1e6, c.rx_rate_max / 1e6);
        std::printf("TX rate        %.3f .. %.3f MS/s\n", c.tx_rate_min / 1e6, c.tx_rate_max / 1e6);
        std::printf("frequency      %.0f .. %.0f MHz\n", c.rx_freq_min / 1e6, c.rx_freq_max / 1e6);
        std::printf("bandwidth      %.3f .. %.3f MHz\n", c.bw_min / 1e6, c.bw_max / 1e6);
        std::printf("formats        %s%s%s\n", c.formats & (1u << PERIR_FMT_CS16) ? "CS16 " : "",
                    c.formats & (1u << PERIR_FMT_CF32) ? "CF32 " : "", c.formats & (1u << PERIR_FMT_CS8) ? "CS8" : "");
        std::printf("MTU            %u samples\n", c.mtu_samples);
        if (c.transport == PERIR_TRANSPORT_USB)
            std::printf("USB budget     %.1f MB/s shared, %.1f MB/s free\n", c.usb_budget_bytes_per_s / 1e6,
                        c.usb_budget_free_bytes_per_s / 1e6);
    }
    perir_close(dev);
    return r ? fail("caps", r) : 0;
}

int cmd_status(const Opts &o)
{
    perir_device *dev = open_dev(o, false);
    if (!dev)
        return 1;
    perir_dev_status s{};
    perir_status r = perir_get_status(dev, &s);
    if (!r) {
        static const char *owners[] = {"none", "PCIe", "USB", "?"};
        std::printf("owner          %s%s\n", owners[s.owner_transport & 3], s.owner_is_me ? " (this handle)" : "");
        std::printf("STATUS         0x%08X\n", s.status_bits);
        std::printf("RX running     %d   TX running %d\n", s.rx_running, s.tx_running);
        std::printf("RX blocks      %u   dropped samples %" PRIu64 "\n", s.rx_blocks, s.rx_dropped);
        std::printf("TX blocks      %u   bad %u   seq gaps %u   underrun samples %" PRIu64 "\n", s.tx_blocks,
                    s.tx_bad_blocks, s.tx_seq_gaps, s.tx_underrun);
        std::printf("IRQ_STATUS     0x%08X\n", s.irq_status);
        std::printf("USB errors     HCRC %u  PCRC %u  resync %u  timeout %u  (host: bad frames %" PRIu64
                    ", stale %" PRIu64 ")\n",
                    s.usb_err_hcrc, s.usb_err_pcrc, s.usb_err_resync, s.usb_err_timeout, s.host_frames_bad,
                    s.host_rsp_stale);
        std::printf("DMA errors     %u\n", s.dma_errors);
    }
    perir_close(dev);
    return r ? fail("status", r) : 0;
}

int cmd_reg(const Opts &o, int argc, char **argv)
{
    if (argc < 2)
        return std::fprintf(stderr, "%s", kUsage), 2;
    bool wr = !std::strcmp(argv[0], "write");
    if ((!wr && std::strcmp(argv[0], "read")) || argc != (wr ? 3 : 2))
        return std::fprintf(stderr, "%s", kUsage), 2;
    uint32_t addr = reg_num(argv[1]), value = wr ? reg_num(argv[2]) : 0;
    perir_device *dev = open_dev(o, wr);
    if (!dev)
        return 1;
    perir_status r;
    if (wr) {
        r = perir_reg_write(dev, addr, value);
    } else {
        uint32_t v = 0;
        r = perir_reg_read(dev, addr, &v);
        if (!r)
            std::printf("0x%05X = 0x%08X\n", addr, v);
    }
    perir_close(dev);
    return r ? fail("register access", r) : 0;
}

perir_device *open_rf(const Opts &o)
{
    perir_device *dev = open_dev(o, true);
    if (!dev)
        return nullptr;
    perir_status r = perir_rf_init(dev);
    perir_caps c{};
    if (!r)
        r = perir_get_caps(dev, &c);
    if (!r && c.transport == PERIR_TRANSPORT_USB)
        r = perir_set_sample_rate(dev, PERIR_DIR_RX, 1.0e6, nullptr);
    if (r) {
        fail("rf init", r);
        perir_close(dev);
        return nullptr;
    }
    return dev;
}

// applies SETTING tokens; returns false (after printing why) on the first failure
bool apply_settings(perir_device *dev, int argc, char **argv)
{
    static const char *modes[] = {"manual", "fast", "slow", "hybrid"};
    int i = 0;
    while (i < argc) {
        std::string what = argv[i];
        perir_status r = PERIR_E_RANGE;
        double applied = 0;
        if (what == "rate" && i + 1 < argc) {
            r = perir_set_sample_rate(dev, PERIR_DIR_RX, num(argv[i + 1]), &applied);
            if (!r)
                std::printf("sample rate %.6f MS/s\n", applied / 1e6);
            i += 2;
        } else if (what == "gainmode" && i + 1 < argc) {
            for (int m = 0; m < 4; m++)
                if (!std::strcmp(argv[i + 1], modes[m]))
                    r = perir_set_gain_mode(dev, m);
            i += 2;
        } else if (what == "gainupdate" && i + 1 < argc) {
            double n = num(argv[i + 1]), db = 0;
            r = n >= 1 && n <= 1000 ? PERIR_OK : PERIR_E_RANGE;
            // the AGC needs a new power measurement for each change; it takes less than its 1 ms
            // update interval (perir_ad9364_init.c, ad9361_gc_update)
            for (int k = 0; !r && k < (int)n; k++) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                r = perir_gain_update(dev);
            }
            if (!r && !perir_get_gain(dev, PERIR_DIR_RX, &db))
                std::printf("rx gain %.0f dB after %d gain updates\n", db, (int)n);
            i += 2;
        } else if ((what == "freq" || what == "bw" || what == "gain") && i + 2 < argc) {
            perir_dir d = dir_of(argv[i + 1]);
            double v = num(argv[i + 2]);
            if (what == "freq") {
                double before = 0, after = 0;
                perir_get_gain_range(dev, d, nullptr, &before, nullptr);
                r = perir_set_frequency(dev, d, v);
                perir_get_gain_range(dev, d, nullptr, &after, nullptr);
                if (!r && after < before)
                    std::printf("%s gain maximum is %.0f dB at this frequency\n", argv[i + 1], after);
            } else if (what == "bw") {
                r = perir_set_bandwidth(dev, d, v, &applied);
                if (!r)
                    std::printf("%s bandwidth %.3f MHz\n", argv[i + 1], applied / 1e6);
            } else {
                r = perir_set_gain(dev, d, v, &applied);
                if (!r)
                    std::printf("%s gain %.2f dB\n", argv[i + 1], applied);
                else if (r == PERIR_E_RANGE && !perir_get_gain_range(dev, d, nullptr, &applied, nullptr))
                    std::fprintf(stderr, "perir: %s gain must be 0 .. %g dB at this frequency\n", argv[i + 1], applied);
            }
            i += 3;
        } else {
            std::fprintf(stderr, "perir: bad setting at '%s'\n%s", argv[i], kUsage);
            return false;
        }
        if (r) {
            fail(("set " + what).c_str(), r);
            return false;
        }
    }
    return true;
}

int cmd_set(const Opts &o, int argc, char **argv)
{
    if (argc < 2)
        return std::fprintf(stderr, "%s", kUsage), 2;
    perir_device *dev = open_rf(o);
    if (!dev)
        return 1;
    bool ok = apply_settings(dev, argc, argv);
    perir_close(dev);
    return ok ? 0 : 1;
}

int cmd_rf(const Opts &o, int argc, char **argv)
{
    if (argc < 1 || std::strcmp(argv[0], "init"))
        return std::fprintf(stderr, "%s", kUsage), 2;
    perir_device *dev = open_rf(o);
    if (!dev)
        return 1;
    perir_close(dev);
    std::printf("AD9364 initialised\n");
    return 0;
}

int cmd_rx(const Opts &o, int argc, char **argv)
{
    if (argc < 3 || std::strcmp(argv[0], "capture"))
        return std::fprintf(stderr, "%s", kUsage), 2;
    const char *file = argv[1];
    double count = num(argv[2]);
    if (count < 1 || count > 1e15)
        return std::fprintf(stderr, "perir: bad sample count '%s'\n", argv[2]), 2;
    uint64_t want = (uint64_t)count;
    bool has_fmt = argc > 3 && (!std::strcmp(argv[3], "cs16") || !std::strcmp(argv[3], "cf32") || !std::strcmp(argv[3], "cs8"));
    perir_format f = fmt_of(has_fmt ? argv[3] : nullptr);
    perir_device *dev = open_rf(o);
    if (!dev)
        return 1;
    if (!apply_settings(dev, argc - 3 - has_fmt, argv + 3 + has_fmt)) {
        perir_close(dev);
        return 1;
    }
    // opened last: a run that fails before this point leaves an existing file alone
    FILE *out = std::fopen(file, "wb");
    if (!out) {
        std::fprintf(stderr, "perir: cannot write %s: %s\n", file, std::strerror(errno));
        perir_close(dev);
        return 1;
    }
    perir_stream *s = nullptr;
    perir_status r = perir_stream_open(dev, PERIR_DIR_RX, f, 0.0, &s);
    if (!r)
        r = perir_stream_start(s);
    std::vector<uint8_t> buf(65536 * sample_bytes(f));
    uint64_t got_total = 0, gaps = 0;
    int file_err = 0;
    while (!r && !file_err && got_total < want) {
        size_t n = std::min<uint64_t>(want - got_total, 65536), got = 0;
        perir_stream_meta meta{};
        r = perir_stream_read(s, buf.data(), n, &got, 1000000, &meta);
        if (r == PERIR_E_TIMEOUT && got)
            r = PERIR_OK;
        if (meta.flags & PERIR_STREAM_DISCONT)
            gaps++;
        size_t put = std::fwrite(buf.data(), sample_bytes(f), got, out);
        if (put != got)
            file_err = errno ? errno : EIO;
        got_total += put;
    }
    perir_stream_state st{};
    if (s) {
        perir_stream_status(s, &st);
        perir_stream_close(s);
    }
    perir_close(dev);
    if (std::fclose(out) && !file_err)
        file_err = errno ? errno : EIO;
    if (file_err) {
        std::fprintf(stderr, "perir: writing %s failed: %s; the file is incomplete\n", file, std::strerror(file_err));
        return 1;
    }
    std::printf("%" PRIu64 " samples written to %s, %" PRIu64 " discontinuities, %" PRIu64 " samples lost\n", got_total,
                file, gaps, st.dropped);
    return r ? fail("rx capture", r) : 0;
}

int cmd_tx(const Opts &o, int argc, char **argv)
{
    if (argc < 2 || std::strcmp(argv[0], "play"))
        return std::fprintf(stderr, "%s", kUsage), 2;
    bool has_fmt = argc > 2 && (!std::strcmp(argv[2], "cs16") || !std::strcmp(argv[2], "cf32") || !std::strcmp(argv[2], "cs8"));
    perir_format f = fmt_of(has_fmt ? argv[2] : nullptr);
    FILE *in = std::fopen(argv[1], "rb");
    if (!in)
        return std::fprintf(stderr, "perir: cannot read %s\n", argv[1]), 1;
    std::vector<uint8_t> data;
    uint8_t chunk[65536];
    size_t k;
    while ((k = std::fread(chunk, 1, sizeof chunk, in)) > 0)
        data.insert(data.end(), chunk, chunk + k);
    std::fclose(in);
    size_t sb = sample_bytes(f), n = data.size() / sb;
    perir_device *dev = open_rf(o);
    if (!dev)
        return 1;
    if (!apply_settings(dev, argc - 2 - has_fmt, argv + 2 + has_fmt)) {
        perir_close(dev);
        return 1;
    }
    perir_dev_status before{};
    perir_get_status(dev, &before);   // TX_UNDERRUN counts since the last counter clear
    perir_stream *s = nullptr;
    perir_status r = perir_stream_open(dev, PERIR_DIR_TX, f, 0.0, &s);
    if (!r)
        r = perir_stream_start(s);
    size_t done = 0;
    while (!r && done < n) {
        size_t put = 0;
        size_t step = std::min<size_t>(n - done, 65536);
        r = perir_stream_write(s, data.data() + done * sb, step, &put, 1000000,
                               done + step == n ? PERIR_STREAM_END_BURST : 0);
        if (r == PERIR_E_TIMEOUT && put)
            r = PERIR_OK;
        done += put;
    }
    if (s) {
        perir_stream_stop(s);   // waits until the burst has left the FPGA
        perir_stream_close(s);
    }
    perir_dev_status after{};
    perir_get_status(dev, &after);
    perir_close(dev);
    std::printf("%zu samples sent, %" PRIu64 " underrun samples\n", done, after.tx_underrun - before.tx_underrun);
    return r ? fail("tx play", r) : 0;
}

} // namespace

int main(int argc, char **argv)
{
    Opts o;
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!std::strcmp(argv[i], "-d") && i + 1 < argc)
            o.uri = argv[++i];
        else if (!std::strcmp(argv[i], "--force"))
            o.force = true;
        else
            return std::fprintf(stderr, "%s", kUsage), 2;
    }
    if (i >= argc)
        return std::fprintf(stderr, "%s", kUsage), 2;
    std::string cmd = argv[i];
    int rest = argc - i - 1;
    char **rv = argv + i + 1;
    if (cmd == "list")
        return cmd_list();
    if (cmd == "info")
        return cmd_info(o);
    if (cmd == "status")
        return cmd_status(o);
    if (cmd == "reg")
        return cmd_reg(o, rest, rv);
    if (cmd == "rf")
        return cmd_rf(o, rest, rv);
    if (cmd == "set")
        return cmd_set(o, rest, rv);
    if (cmd == "rx")
        return cmd_rx(o, rest, rv);
    if (cmd == "tx")
        return cmd_tx(o, rest, rv);
    std::fprintf(stderr, "%s", kUsage);
    return 2;
}
