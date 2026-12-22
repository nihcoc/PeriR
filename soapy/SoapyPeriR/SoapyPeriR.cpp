// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// SoapyPeriR: SoapySDR 0.8 module for the PeriR SDR (driver key "perir"). Every call goes to
// libperir (host/library/include/perir.h); this module holds no transport, register or RF
// logic (AGENTS.md rule 12, spec Section 25, docs/host-api.md section 9).
//
// Application behaviour it allows for (gr-osmosdr, gr-soapy, SDR++, SDRangel, CubicSDR
// sources in references/): setters arrive while streaming and from other threads than
// readStream; out-of-range values are clamped to the reported range with a log message
// rather than thrown, so an application never aborts on a setter; a perir_stream is
// single-threaded, so each stream has its own lock, and a sample-rate change stops,
// reconfigures and restarts the active streams under those locks.
#include <SoapySDR/Device.hpp>
#include <SoapySDR/Formats.hpp>
#include <SoapySDR/Logger.hpp>
#include <SoapySDR/Registry.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "perir.h"

namespace {

std::string err(const char *what, perir_status s)
{
    return std::string("SoapyPeriR: ") + what + ": " + perir_strerror(s);
}

double clampv(double v, double lo, double hi, const char *what)
{
    if (v < lo || v > hi) {
        double c = std::min(std::max(v, lo), hi);
        SoapySDR::logf(SOAPY_SDR_WARNING, "SoapyPeriR: %s %g outside %g..%g, using %g", what, v, lo, hi, c);
        return c;
    }
    return v;
}

perir_dir pdir(int direction)
{
    return direction == SOAPY_SDR_RX ? PERIR_DIR_RX : PERIR_DIR_TX;
}

size_t sample_bytes(perir_format f)
{
    return f == PERIR_FMT_CF32 ? 8 : f == PERIR_FMT_CS16 ? 4 : 2;
}

struct PeriRStream {
    int direction = SOAPY_SDR_RX;
    perir_format fmt = PERIR_FMT_CF32;
    perir_stream *s = nullptr;     // opened at activate, closed at deactivate
    bool active = false;
    std::mutex m;
    // RX: samples after a discontinuity, held back so SOAPY_SDR_OVERFLOW comes first
    std::vector<uint8_t> pend;
    size_t pend_n = 0, pend_off = 0;
    bool pend_last = false;
    // TX: underrun count already reported
    uint64_t underrun_seen = 0;
};

class SoapyPeriR : public SoapySDR::Device {
public:
    explicit SoapyPeriR(const SoapySDR::Kwargs &args)
    {
        uri_ = args.count("uri") ? args.at("uri") : "";
        std::string t = args.count("transport") ? args.at("transport") : "";
        std::string ser = args.count("serial") ? args.at("serial") : "";
        if (uri_.empty() && t.empty() && ser.empty()) {
            // no address at all (SoapySDR normally passes a find result): the first device
            perir_device_info d{};
            size_t n = 0;
            uri_ = perir_enumerate(&d, 1, &n) == PERIR_OK && n ? d.uri : "pcie:0";
        } else if (uri_.empty()) {
            uri_ = t == "pcie" ? "pcie:" + (ser.empty() ? std::string("0") : ser) : "usb:" + ser;
        }
        perir_status r = perir_open(uri_.c_str(), &dev_);
        if (r)
            throw std::runtime_error(err(("open " + uri_).c_str(), r));
        bool force = args.count("force") && args.at("force") == "1";
        r = perir_acquire(dev_, force ? 1 : 0);
        if (!r && !(args.count("rf_init") && args.at("rf_init") == "0"))
            r = perir_rf_init(dev_);
        if (!r)
            r = perir_get_caps(dev_, &caps_);
        if (!r && caps_.transport == PERIR_TRANSPORT_USB) {
            // a rate the USB budget can carry; the AD9364 default (30.72 MS/s) cannot
            double applied = 0;
            r = perir_set_sample_rate(dev_, PERIR_DIR_RX, 1.0e6, &applied);
        }
        if (r) {
            perir_close(dev_);
            throw std::runtime_error(err("init", r));
        }
    }

    ~SoapyPeriR() override
    {
        for (PeriRStream *st : {&rx_, &tx_}) {
            std::lock_guard<std::mutex> l(st->m);
            close_locked(*st);
        }
        perir_close(dev_);
    }

    // ------------------------------------------------------------ identification
    std::string getDriverKey() const override { return "perir"; }
    std::string getHardwareKey() const override { return "PeriR"; }

    SoapySDR::Kwargs getHardwareInfo() const override
    {
        SoapySDR::Kwargs k;
        k["uri"] = uri_;
        k["transport"] = transport_name();
        char v[32];
        std::snprintf(v, sizeof v, "0x%08X", perir_api_version());
        k["libperir_api"] = v;
        return k;
    }

    size_t getNumChannels(const int) const override { return 1; }
    bool getFullDuplex(const int, const size_t) const override { return caps_.full_duplex != 0; }

    // ------------------------------------------------------------ streams
    std::vector<std::string> getStreamFormats(const int, const size_t) const override
    {
        std::vector<std::string> f{SOAPY_SDR_CF32, SOAPY_SDR_CS16};
        if (caps_.formats & (1u << PERIR_FMT_CS8))
            f.push_back(SOAPY_SDR_CS8);
        return f;
    }

    std::string getNativeStreamFormat(const int, const size_t, double &fullScale) const override
    {
        fullScale = caps_.native_full_scale;
        return SOAPY_SDR_CS16;
    }

    SoapySDR::Stream *setupStream(const int direction, const std::string &format,
                                  const std::vector<size_t> &channels, const SoapySDR::Kwargs &) override
    {
        if (channels.size() > 1 || (channels.size() == 1 && channels[0] != 0))
            throw std::runtime_error("SoapyPeriR: one channel per direction (1R1T)");
        perir_format f;
        if (format == SOAPY_SDR_CF32)
            f = PERIR_FMT_CF32;
        else if (format == SOAPY_SDR_CS16)
            f = PERIR_FMT_CS16;
        else if (format == SOAPY_SDR_CS8 && (caps_.formats & (1u << PERIR_FMT_CS8)))
            f = PERIR_FMT_CS8;
        else
            throw std::runtime_error("SoapyPeriR: unsupported stream format " + format);
        PeriRStream &st = direction == SOAPY_SDR_RX ? rx_ : tx_;
        std::lock_guard<std::mutex> l(st.m);
        close_locked(st);
        st.direction = direction;
        st.fmt = f;
        return reinterpret_cast<SoapySDR::Stream *>(&st);
    }

    void closeStream(SoapySDR::Stream *stream) override
    {
        PeriRStream &st = *reinterpret_cast<PeriRStream *>(stream);
        std::lock_guard<std::mutex> l(st.m);
        close_locked(st);
    }

    size_t getStreamMTU(SoapySDR::Stream *) const override { return caps_.mtu_samples; }

    int activateStream(SoapySDR::Stream *stream, const int, const long long, const size_t) override
    {
        PeriRStream &st = *reinterpret_cast<PeriRStream *>(stream);
        std::lock_guard<std::mutex> l(st.m);
        perir_status r = start_locked(st);
        if (r) {
            SoapySDR::logf(SOAPY_SDR_ERROR, "%s", err("activateStream", r).c_str());
            return SOAPY_SDR_STREAM_ERROR;
        }
        return 0;
    }

    int deactivateStream(SoapySDR::Stream *stream, const int, const long long) override
    {
        PeriRStream &st = *reinterpret_cast<PeriRStream *>(stream);
        std::lock_guard<std::mutex> l(st.m);
        close_locked(st);
        return 0;
    }

    int readStream(SoapySDR::Stream *stream, void *const *buffs, const size_t numElems, int &flags,
                   long long &timeNs, const long timeoutUs) override
    {
        PeriRStream &st = *reinterpret_cast<PeriRStream *>(stream);
        flags = 0;
        timeNs = 0;
        std::unique_lock<std::mutex> l(st.m);
        size_t sb = sample_bytes(st.fmt);
        if (st.pend_n) {
            size_t n = std::min(numElems, st.pend_n);
            std::memcpy(buffs[0], st.pend.data() + st.pend_off * sb, n * sb);
            st.pend_off += n;
            st.pend_n -= n;
            if (!st.pend_n && st.pend_last)
                flags |= SOAPY_SDR_END_BURST;
            return (int)n;
        }
        if (!st.active || !st.s) {
            l.unlock();
            std::this_thread::sleep_for(std::chrono::microseconds(std::max(0L, timeoutUs)));
            return SOAPY_SDR_TIMEOUT;
        }
        size_t got = 0;
        perir_stream_meta meta{};
        perir_status r = perir_stream_read(st.s, buffs[0], numElems, &got, timeoutUs, &meta);
        if (got && (meta.flags & PERIR_STREAM_DISCONT)) {
            // report the loss first; hand the samples after the gap out on the next call
            st.pend.assign(static_cast<uint8_t *>(buffs[0]), static_cast<uint8_t *>(buffs[0]) + got * sb);
            st.pend_n = got;
            st.pend_off = 0;
            st.pend_last = (meta.flags & PERIR_STREAM_LAST) != 0;
            return SOAPY_SDR_OVERFLOW;
        }
        if (got) {
            if (meta.flags & PERIR_STREAM_LAST)
                flags |= SOAPY_SDR_END_BURST;
            return (int)got;
        }
        return map_err(r);
    }

    int writeStream(SoapySDR::Stream *stream, const void *const *buffs, const size_t numElems, int &flags,
                    const long long, const long timeoutUs) override
    {
        PeriRStream &st = *reinterpret_cast<PeriRStream *>(stream);
        std::lock_guard<std::mutex> l(st.m);
        if (!st.active || !st.s)
            return SOAPY_SDR_STREAM_ERROR;
        uint32_t pf = (flags & SOAPY_SDR_END_BURST) ? PERIR_STREAM_END_BURST : 0;
        size_t put = 0;
        perir_status r = perir_stream_write(st.s, buffs[0], numElems, &put, timeoutUs, pf);
        flags = 0;
        if (put)
            return (int)put;
        return numElems == 0 && r == PERIR_OK ? 0 : map_err(r);
    }

    // TX underruns, polled from libperir's counter (the FPGA zero-fills and counts, never repeats)
    int readStreamStatus(SoapySDR::Stream *stream, size_t &chanMask, int &flags, long long &timeNs,
                         const long timeoutUs) override
    {
        PeriRStream &st = *reinterpret_cast<PeriRStream *>(stream);
        chanMask = 1;
        flags = 0;
        timeNs = 0;
        if (st.direction != SOAPY_SDR_TX)
            return SOAPY_SDR_NOT_SUPPORTED;
        auto end = std::chrono::steady_clock::now() + std::chrono::microseconds(std::max(0L, timeoutUs));
        for (;;) {
            {
                std::lock_guard<std::mutex> l(st.m);
                if (st.active && st.s) {
                    perir_stream_state ss{};
                    if (perir_stream_status(st.s, &ss) == PERIR_OK && ss.dropped > st.underrun_seen) {
                        st.underrun_seen = ss.dropped;
                        return SOAPY_SDR_UNDERFLOW;
                    }
                }
            }
            if (std::chrono::steady_clock::now() >= end)
                return SOAPY_SDR_TIMEOUT;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    // ------------------------------------------------------------ antennas (one port each way)
    std::vector<std::string> listAntennas(const int direction, const size_t) const override
    {
        return {direction == SOAPY_SDR_RX ? "RX1A" : "TX1A"};
    }

    void setAntenna(const int direction, const size_t, const std::string &name) override
    {
        if (name != listAntennas(direction, 0)[0])
            SoapySDR::logf(SOAPY_SDR_WARNING, "SoapyPeriR: antenna %s does not exist, keeping %s", name.c_str(),
                           listAntennas(direction, 0)[0].c_str());
    }

    std::string getAntenna(const int direction, const size_t) const override { return listAntennas(direction, 0)[0]; }

    // ------------------------------------------------------------ gain
    std::vector<std::string> listGains(const int direction, const size_t) const override
    {
        return {direction == SOAPY_SDR_RX ? "PGA" : "ATT"};
    }

    bool hasGainMode(const int direction, const size_t) const override { return direction == SOAPY_SDR_RX; }

    void setGainMode(const int direction, const size_t, const bool automatic) override
    {
        if (direction != SOAPY_SDR_RX)
            return;
        perir_status r = perir_set_gain_mode(dev_, automatic ? PERIR_GAIN_AGC_SLOW : PERIR_GAIN_MANUAL);
        if (r)
            SoapySDR::logf(SOAPY_SDR_ERROR, "%s", err("setGainMode", r).c_str());
    }

    bool getGainMode(const int direction, const size_t) const override
    {
        int m = PERIR_GAIN_MANUAL;
        if (direction == SOAPY_SDR_RX)
            perir_get_gain_mode(dev_, &m);
        return m != PERIR_GAIN_MANUAL;
    }

    void setGain(const int direction, const size_t, const double value) override
    {
        SoapySDR::Range rg = getGainRange(direction, 0);
        double v = clampv(value, rg.minimum(), rg.maximum(), "gain");
        double applied = 0;
        perir_status r = perir_set_gain(dev_, pdir(direction), v, &applied);
        if (r == PERIR_E_STATE)
            SoapySDR::logf(SOAPY_SDR_INFO, "SoapyPeriR: RX gain is set by the AGC; switch the gain mode to manual");
        else if (r)
            SoapySDR::logf(SOAPY_SDR_ERROR, "%s", err("setGain", r).c_str());
    }

    void setGain(const int direction, const size_t channel, const std::string &, const double value) override
    {
        setGain(direction, channel, value);
    }

    double getGain(const int direction, const size_t) const override
    {
        double g = 0;
        perir_get_gain(dev_, pdir(direction), &g);
        return g;
    }

    double getGain(const int direction, const size_t channel, const std::string &) const override
    {
        return getGain(direction, channel);
    }

    SoapySDR::Range getGainRange(const int direction, const size_t) const override
    {
        // RX: the maximum at the current frequency; the widest range before the RF is initialised
        double lo = 0.0, hi = direction == SOAPY_SDR_RX ? 73.0 : 89.75, step = direction == SOAPY_SDR_RX ? 1.0 : 0.25;
        perir_get_gain_range(dev_, pdir(direction), &lo, &hi, &step);
        return SoapySDR::Range(lo, hi, step);
    }

    SoapySDR::Range getGainRange(const int direction, const size_t channel, const std::string &) const override
    {
        return getGainRange(direction, channel);
    }

    // ------------------------------------------------------------ frequency
    std::vector<std::string> listFrequencies(const int, const size_t) const override { return {"RF"}; }

    void setFrequency(const int direction, const size_t, const std::string &, const double frequency,
                      const SoapySDR::Kwargs &) override
    {
        double lo = direction == SOAPY_SDR_RX ? caps_.rx_freq_min : caps_.tx_freq_min;
        double hi = direction == SOAPY_SDR_RX ? caps_.rx_freq_max : caps_.tx_freq_max;
        const double gmax = getGainRange(direction, 0).maximum();
        perir_status r = perir_set_frequency(dev_, pdir(direction), clampv(frequency, lo, hi, "frequency"));
        if (r)
            SoapySDR::logf(SOAPY_SDR_ERROR, "%s", err("setFrequency", r).c_str());
        const double now = getGainRange(direction, 0).maximum();
        if (now < gmax)
            SoapySDR::logf(SOAPY_SDR_INFO, "SoapyPeriR: the RX gain maximum is %g dB at this frequency (was %g dB)", now, gmax);
    }

    void setFrequency(const int direction, const size_t channel, const double frequency,
                      const SoapySDR::Kwargs &args) override
    {
        setFrequency(direction, channel, "RF", frequency, args);
    }

    double getFrequency(const int direction, const size_t, const std::string &) const override
    {
        double f = 0;
        perir_get_frequency(dev_, pdir(direction), &f);
        return f;
    }

    double getFrequency(const int direction, const size_t channel) const override
    {
        return getFrequency(direction, channel, "RF");
    }

    SoapySDR::RangeList getFrequencyRange(const int direction, const size_t) const override
    {
        return direction == SOAPY_SDR_RX ? SoapySDR::RangeList{SoapySDR::Range(caps_.rx_freq_min, caps_.rx_freq_max)}
                                         : SoapySDR::RangeList{SoapySDR::Range(caps_.tx_freq_min, caps_.tx_freq_max)};
    }

    SoapySDR::RangeList getFrequencyRange(const int direction, const size_t channel, const std::string &) const override
    {
        return getFrequencyRange(direction, channel);
    }

    // ------------------------------------------------------------ sample rate (one rate for RX and TX)
    void setSampleRate(const int direction, const size_t, const double rate) override
    {
        SoapySDR::Range rg = getSampleRateRange(direction, 0)[0];
        double v = clampv(rate, rg.minimum(), rg.maximum(), "sample rate");
        std::lock_guard<std::mutex> lr(rx_.m);
        std::lock_guard<std::mutex> lt(tx_.m);
        bool rx_was = rx_.active, tx_was = tx_.active;
        close_locked(rx_);
        close_locked(tx_);
        double applied = 0;
        perir_status r = perir_set_sample_rate(dev_, pdir(direction), v, &applied);
        if (r)
            SoapySDR::logf(SOAPY_SDR_ERROR, "%s (requested %g S/s)", err("setSampleRate", r).c_str(), v);
        for (auto p : {std::make_pair(&rx_, rx_was), std::make_pair(&tx_, tx_was)}) {
            if (!p.second)
                continue;
            perir_status rs = start_locked(*p.first);
            if (rs)
                SoapySDR::logf(SOAPY_SDR_ERROR, "%s", err("restart after a rate change", rs).c_str());
        }
    }

    double getSampleRate(const int direction, const size_t) const override
    {
        double s = 0;
        perir_get_sample_rate(dev_, pdir(direction), &s);
        return s;
    }

    SoapySDR::RangeList getSampleRateRange(const int direction, const size_t) const override
    {
        return {direction == SOAPY_SDR_RX ? SoapySDR::Range(caps_.rx_rate_min, caps_.rx_rate_max)
                                          : SoapySDR::Range(caps_.tx_rate_min, caps_.tx_rate_max)};
    }

    std::vector<double> listSampleRates(const int direction, const size_t) const override
    {
        static const double pcie[] = {2.5e6, 5e6, 10e6, 20e6, 30.72e6, 40e6, 61.44e6};
        static const double usb[] = {48e3, 96e3, 192e3, 250e3, 500e3, 1e6, 2e6};
        SoapySDR::Range rg = getSampleRateRange(direction, 0)[0];
        std::vector<double> out;
        for (double v : caps_.transport == PERIR_TRANSPORT_PCIE ? std::vector<double>(pcie, pcie + 7)
                                                                : std::vector<double>(usb, usb + 7))
            if (v >= rg.minimum() && v <= rg.maximum())
                out.push_back(v);
        return out;
    }

    // ------------------------------------------------------------ bandwidth
    void setBandwidth(const int direction, const size_t, const double bw) override
    {
        double applied = 0;
        perir_status r = perir_set_bandwidth(dev_, pdir(direction), clampv(bw, caps_.bw_min, caps_.bw_max, "bandwidth"),
                                             &applied);
        if (r)
            SoapySDR::logf(SOAPY_SDR_ERROR, "%s", err("setBandwidth", r).c_str());
    }

    double getBandwidth(const int direction, const size_t) const override
    {
        double b = 0;
        perir_get_bandwidth(dev_, pdir(direction), &b);
        return b;
    }

    SoapySDR::RangeList getBandwidthRange(const int, const size_t) const override
    {
        return {SoapySDR::Range(caps_.bw_min, caps_.bw_max)};
    }

    std::vector<double> listBandwidths(const int, const size_t) const override
    {
        return {200e3, 1e6, 2e6, 5e6, 10e6, 20e6, 40e6, 56e6};
    }

    // ------------------------------------------------------------ settings (replace a PC control GUI)
    SoapySDR::ArgInfoList getSettingInfo() const override
    {
        SoapySDR::ArgInfoList l;
        auto ro = [&l](const char *key, const char *name, const char *desc) {
            SoapySDR::ArgInfo a;
            a.key = key;
            a.name = name;
            a.description = std::string(desc) + " (read-only)";
            a.type = SoapySDR::ArgInfo::STRING;
            l.push_back(a);
        };
        ro("transport", "Transport", "pcie or usb");
        ro("rx_dropped", "RX dropped samples", "samples the FPGA dropped since the counters were cleared");
        ro("tx_underrun", "TX underrun samples", "zero samples inserted during bursts");
        ro("usb_framing_errors", "USB framing errors", "FPGA header and payload CRC failures");
        SoapySDR::ArgInfo g;
        g.key = "rx_gain_mode";
        g.name = "RX gain control";
        g.description = "AD9364 RX gain control mode";
        g.type = SoapySDR::ArgInfo::STRING;
        g.value = "manual";
        g.options = {"manual", "fast", "slow"};
        if (caps_.caps_bits & PERIR_CAP_GAIN_UPDATE)
            g.options.push_back("hybrid");
        l.push_back(g);
        if (caps_.caps_bits & PERIR_CAP_GAIN_UPDATE) {
            SoapySDR::ArgInfo u;
            u.key = "rx_gain_update";
            u.name = "RX gain update";
            u.description = "hybrid gain mode: write any value to allow one gain change; the gain moves only then";
            u.type = SoapySDR::ArgInfo::STRING;
            l.push_back(u);
        }
        return l;
    }

    void writeSetting(const std::string &key, const std::string &value) override
    {
        if (key == "rx_gain_update") {
            perir_status r = perir_gain_update(dev_);
            if (r)
                SoapySDR::logf(SOAPY_SDR_ERROR, "%s", err("rx_gain_update", r).c_str());
            return;
        }
        if (key != "rx_gain_mode") {
            SoapySDR::logf(SOAPY_SDR_WARNING, "SoapyPeriR: setting %s is read-only or unknown", key.c_str());
            return;
        }
        static const char *names[] = {"manual", "fast", "slow", "hybrid"};
        for (int m = 0; m < 4; m++)
            if (value == names[m]) {
                perir_status r = perir_set_gain_mode(dev_, m);
                if (r)
                    SoapySDR::logf(SOAPY_SDR_ERROR, "%s", err("rx_gain_mode", r).c_str());
                return;
            }
        SoapySDR::logf(SOAPY_SDR_WARNING, "SoapyPeriR: rx_gain_mode %s unknown", value.c_str());
    }

    std::string readSetting(const std::string &key) const override
    {
        if (key == "transport")
            return transport_name();
        if (key == "rx_gain_mode") {
            static const char *names[] = {"manual", "fast", "slow", "hybrid"};
            int m = 0;
            perir_get_gain_mode(dev_, &m);
            return m >= 0 && m < 4 ? names[m] : "";
        }
        perir_dev_status s{};
        if (perir_get_status(dev_, &s))
            return "";
        if (key == "rx_dropped")
            return std::to_string(s.rx_dropped);
        if (key == "tx_underrun")
            return std::to_string(s.tx_underrun);
        if (key == "usb_framing_errors")
            return std::to_string((unsigned long long)s.usb_err_hcrc + s.usb_err_pcrc);
        return "";
    }

private:
    std::string transport_name() const { return caps_.transport == PERIR_TRANSPORT_PCIE ? "pcie" : "usb"; }

    static int map_err(perir_status r)
    {
        switch (r) {
        case PERIR_E_TIMEOUT: return SOAPY_SDR_TIMEOUT;
        case PERIR_E_PROTOCOL: return SOAPY_SDR_CORRUPTION;
        case PERIR_OK: return SOAPY_SDR_TIMEOUT;   // nothing delivered within the timeout
        default: return SOAPY_SDR_STREAM_ERROR;
        }
    }

    perir_status start_locked(PeriRStream &st)
    {
        if (st.active)
            return PERIR_OK;
        perir_status r = perir_stream_open(dev_, pdir(st.direction), st.fmt, 0.0, &st.s);
        if (!r)
            r = perir_stream_start(st.s);
        if (r) {
            if (st.s)
                perir_stream_close(st.s);
            st.s = nullptr;
            return r;
        }
        st.active = true;
        st.pend_n = 0;
        // the FPGA's underrun counter runs since the last counter clear: report only new ones
        perir_stream_state ss{};
        st.underrun_seen = st.direction == SOAPY_SDR_TX && perir_stream_status(st.s, &ss) == PERIR_OK ? ss.dropped : 0;
        return PERIR_OK;
    }

    void close_locked(PeriRStream &st)
    {
        if (st.s) {
            perir_stream_stop(st.s);
            perir_stream_close(st.s);
        }
        st.s = nullptr;
        st.active = false;
        st.pend_n = 0;
    }

    perir_device *dev_ = nullptr;
    perir_caps caps_{};
    std::string uri_;
    PeriRStream rx_, tx_;
};

SoapySDR::KwargsList find_perir(const SoapySDR::Kwargs &args)
{
    SoapySDR::KwargsList out;
    size_t n = 0;
    if (perir_enumerate(nullptr, 0, &n) != PERIR_OK || n == 0)
        return out;
    std::vector<perir_device_info> list(n);
    if (perir_enumerate(list.data(), n, &n) != PERIR_OK)
        return out;
    for (size_t i = 0; i < n && i < list.size(); i++) {
        const perir_device_info &d = list[i];
        std::string t = d.transport == PERIR_TRANSPORT_PCIE ? "pcie" : "usb";
        if (args.count("transport") && args.at("transport") != t)
            continue;
        if (args.count("serial") && args.at("serial") != d.serial)
            continue;
        if (args.count("uri") && args.at("uri") != d.uri)
            continue;
        SoapySDR::Kwargs k;
        k["driver"] = "perir";
        k["uri"] = d.uri;
        k["transport"] = t;
        k["serial"] = d.serial;
        k["label"] = std::string("PeriR ") + d.description + " [" + d.uri + "]";
        out.push_back(k);
    }
    return out;
}

SoapySDR::Device *make_perir(const SoapySDR::Kwargs &args)
{
    return new SoapyPeriR(args);
}

SoapySDR::Registry register_perir("perir", &find_perir, &make_perir, SOAPY_SDR_ABI_VERSION);

} // namespace
