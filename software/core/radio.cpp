// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
#include "radio.hpp"

#include "../dsp/spectrum.hpp"

#include <QFile>
#include <QFileInfo>
#include <QMetaObject>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>

namespace perir::core {

namespace {

constexpr std::size_t kRxChunk = 16384;          // samples per perir_stream_read
constexpr std::int64_t kRxTimeoutUs = 100000;    // lets the thread see a stop within 0.1 s
constexpr std::size_t kTxChunk = 16384;
constexpr std::int64_t kTxTimeoutUs = 200000;
constexpr auto kSpectrumPeriod = std::chrono::milliseconds(40);  // 25 spectra per second
constexpr auto kFramePeriod = std::chrono::milliseconds(5);      // at most 200 FFTs per second

} // namespace

QString formatStatus(perir_status st)
{
    return QStringLiteral("%1 (%2)").arg(QString::fromUtf8(perir_strerror(st))).arg(st);
}

Radio::Radio(QObject *parent) : QObject(parent)
{
    qRegisterMetaType<perir::core::RadioStatus>("perir::core::RadioStatus");
    statusTimer_.setInterval(500);
    connect(&statusTimer_, &QTimer::timeout, this, &Radio::pollStatus);
}

Radio::~Radio()
{
    close();
}

bool Radio::check(perir_status st, const char *what)
{
    if (st == PERIR_OK)
        return true;
    lastError_ = QStringLiteral("%1: %2").arg(QString::fromUtf8(what), formatStatus(st));
    emit errorOccurred(lastError_);
    return false;
}

// ---------------------------------------------------------------- device

bool Radio::open(const QString &uri)
{
    close();
    uri_ = uri;
    perir_device *d = nullptr;
    perir_status st = perir_open(uri.toUtf8().constData(), &d);
    if (st != PERIR_OK) {
        lastError_ = QStringLiteral("No device at %1: %2").arg(uri, formatStatus(st));
        emit deviceChanged(false, lastError_);
        return false;
    }
    dev_ = d;
    perir_get_caps(dev_, &caps_);
    // a saved or default rate the open transport cannot stream (for example the PCIe default
    // on USB) is replaced by one inside its range
    if (set_.rateSps < caps_.rx_rate_min || set_.rateSps > caps_.rx_rate_max)
        set_.rateSps = std::min(std::max(1.0e6, caps_.rx_rate_min), caps_.rx_rate_max);

    st = perir_acquire(dev_, 0);
    if (st != PERIR_OK) {
        // stay open read-only so the status strip can show who owns the board
        owner_ = false;
        lastError_ = st == PERIR_E_BUSY
                         ? QStringLiteral("%1 is owned by another process or transport (read-only)").arg(uri)
                         : QStringLiteral("acquire %1: %2").arg(uri, formatStatus(st));
        statusTimer_.start();
        emit deviceChanged(true, lastError_);
        pollStatus();
        return false;
    }
    owner_ = true;
    st = perir_rf_init(dev_);
    if (st != PERIR_OK) {
        lastError_ = QStringLiteral("rf_init: %1").arg(formatStatus(st));
        statusTimer_.start();
        emit deviceChanged(true, lastError_);
        return false;
    }
    lastError_.clear();
    const bool applied = applyAll();
    statusTimer_.start();
    emit deviceChanged(true, applied ? QStringLiteral("%1 ready").arg(uri)
                                     : QStringLiteral("%1 open, but a setting failed: %2").arg(uri, lastError_));
    pollStatus();
    return true;
}

void Radio::close()
{
    stopTx();
    stopRx();
    statusTimer_.stop();
    if (dev_) {
        perir_close(dev_);   // releases ownership
        dev_ = nullptr;
        owner_ = false;
        emit deviceChanged(false, QStringLiteral("closed"));
    }
}

void Radio::pollStatus()
{
    // libperir holds the device lock while a TX stop waits for the burst to end; a status read
    // would wait for it here, in the GUI thread
    if (txStopping_)
        return;
    RadioStatus s;
    s.ringDropped = ring_.overruns();
    s.streamDropped = streamDropped_.load();
    s.rxRunning = rxRunning();
    s.txRunning = txRunning();
    if (dev_) {
        perir_dev_status ds{};
        if (perir_get_status(dev_, &ds) == PERIR_OK) {
            s.valid = true;
            s.ownerTransport = ds.owner_transport;
            s.ownerIsMe = ds.owner_is_me != 0;
            s.rxDropped = ds.rx_dropped;
            s.txUnderrun = ds.tx_underrun;
            s.usbHcrc = ds.usb_err_hcrc;
            s.usbPcrc = ds.usb_err_pcrc;
            s.usbResync = ds.usb_err_resync;
            s.usbTimeout = ds.usb_err_timeout;
            s.hostFramesBad = ds.host_frames_bad;
            s.dmaErrors = ds.dma_errors;
        }
        s.transport = caps_.transport;
    }
    emit statusUpdated(s);
}

// ---------------------------------------------------------------- settings

bool Radio::applyAll()
{
    if (!dev_ || !owner_)
        return false;
    bool ok = true;
    double applied = 0.0;
    ok &= check(perir_set_sample_rate(dev_, PERIR_DIR_RX, set_.rateSps, &applied), "sample rate");
    if (ok)
        set_.rateSps = applied;
    if (check(perir_set_bandwidth(dev_, PERIR_DIR_RX, set_.bandwidthHz, &applied), "RX bandwidth"))
        set_.bandwidthHz = applied;
    else
        ok = false;
    perir_set_bandwidth(dev_, PERIR_DIR_TX, set_.bandwidthHz, nullptr);
    ok &= check(perir_set_frequency(dev_, PERIR_DIR_RX, set_.rxFreqHz), "RX frequency");
    ok &= check(perir_set_frequency(dev_, PERIR_DIR_TX, set_.txFreqHz), "TX frequency");
    // a stored hybrid mode with an FPGA image that has no gain-update output
    if (set_.gainMode == PERIR_GAIN_AGC_HYBRID && !hasGainUpdate())
        set_.gainMode = PERIR_GAIN_MANUAL;
    ok &= check(perir_set_gain_mode(dev_, set_.gainMode), "gain mode");
    if (set_.gainMode == PERIR_GAIN_MANUAL) {
        if (check(perir_set_gain(dev_, PERIR_DIR_RX, std::min(set_.rxGainDb, rxGainMax()), &applied), "RX gain"))
            set_.rxGainDb = applied;
        else
            ok = false;
    }
    if (check(perir_set_gain(dev_, PERIR_DIR_TX, set_.txGainDb, &applied), "TX gain"))
        set_.txGainDb = applied;
    else
        ok = false;
    centreHz_ = set_.rxFreqHz;
    rateSps_ = set_.rateSps;
    emit settingsChanged();
    return ok;
}

bool Radio::setRxFrequency(double hz)
{
    set_.rxFreqHz = hz;
    bool ok = true;
    if (dev_ && owner_) {
        ok = check(perir_set_frequency(dev_, PERIR_DIR_RX, hz), "RX frequency");
        double rb = 0.0;
        if (perir_get_frequency(dev_, PERIR_DIR_RX, &rb) == PERIR_OK)
            set_.rxFreqHz = rb;
        // a band with a lower maximum gain lowers the gain; show what the device now has
        if (set_.gainMode == PERIR_GAIN_MANUAL)
            set_.rxGainDb = std::min(set_.rxGainDb, rxGainMax());
    }
    centreHz_ = set_.rxFreqHz;
    resetAverage_ = true;
    emit settingsChanged();
    return ok;
}

bool Radio::restartRxAround(const std::function<bool()> &change)
{
    if (txRunning()) {
        lastError_ = QStringLiteral("stop TX before changing rate or bandwidth");
        emit errorOccurred(lastError_);
        return false;
    }
    const bool wasRunning = rxRunning();
    if (wasRunning)
        stopRx();
    const bool ok = change();
    if (wasRunning)
        startRx();
    emit settingsChanged();
    return ok;
}

bool Radio::setSampleRate(double sps)
{
    if (!dev_ || !owner_) {
        set_.rateSps = sps;
        rateSps_ = sps;
        emit settingsChanged();
        return true;
    }
    return restartRxAround([&] {
        double applied = 0.0;
        if (!check(perir_set_sample_rate(dev_, PERIR_DIR_RX, sps, &applied), "sample rate"))
            return false;
        set_.rateSps = applied;
        rateSps_ = applied;
        return true;
    });
}

bool Radio::setBandwidth(double hz)
{
    if (!dev_ || !owner_) {
        set_.bandwidthHz = hz;
        emit settingsChanged();
        return true;
    }
    return restartRxAround([&] {
        double applied = 0.0;
        if (!check(perir_set_bandwidth(dev_, PERIR_DIR_RX, hz, &applied), "RX bandwidth"))
            return false;
        set_.bandwidthHz = applied;
        perir_set_bandwidth(dev_, PERIR_DIR_TX, hz, nullptr);   // 1R1T: keep TX alongside
        return true;
    });
}

double Radio::rxGainMax() const
{
    double max = 73.0;
    if (dev_)
        perir_get_gain_range(dev_, PERIR_DIR_RX, nullptr, &max, nullptr);
    return max;
}

bool Radio::setRxGain(double db)
{
    db = std::min(db, rxGainMax());
    set_.rxGainDb = db;
    bool ok = true;
    if (dev_ && owner_ && set_.gainMode == PERIR_GAIN_MANUAL) {
        double applied = db;
        ok = check(perir_set_gain(dev_, PERIR_DIR_RX, db, &applied), "RX gain");
        if (ok)
            set_.rxGainDb = applied;
    }
    emit settingsChanged();
    return ok;
}

bool Radio::hasGainUpdate() const
{
    return !dev_ || (caps_.caps_bits & PERIR_CAP_GAIN_UPDATE);
}

bool Radio::gainUpdate(double *db)
{
    return dev_ && owner_ && check(perir_gain_update(dev_), "gain update") &&
           check(perir_get_gain(dev_, PERIR_DIR_RX, db), "RX gain");
}

bool Radio::setGainMode(int mode)
{
    set_.gainMode = mode;
    bool ok = true;
    if (dev_ && owner_) {
        ok = check(perir_set_gain_mode(dev_, mode), "gain mode");
        if (ok && mode == PERIR_GAIN_MANUAL) {
            set_.rxGainDb = std::min(set_.rxGainDb, rxGainMax());
            ok = check(perir_set_gain(dev_, PERIR_DIR_RX, set_.rxGainDb, nullptr), "RX gain");
        }
    }
    emit settingsChanged();
    return ok;
}

bool Radio::setTxFrequency(double hz)
{
    set_.txFreqHz = hz;
    bool ok = true;
    if (dev_ && owner_)
        ok = check(perir_set_frequency(dev_, PERIR_DIR_TX, hz), "TX frequency");
    emit settingsChanged();
    return ok;
}

bool Radio::setTxGain(double db)
{
    set_.txGainDb = db;
    bool ok = true;
    if (dev_ && owner_) {
        double applied = db;
        ok = check(perir_set_gain(dev_, PERIR_DIR_TX, db, &applied), "TX gain");
        if (ok)
            set_.txGainDb = applied;
    }
    emit settingsChanged();
    return ok;
}

// ---------------------------------------------------------------- RX

bool Radio::startRx()
{
    if (rxStream_)
        return true;
    if (!dev_ || !owner_) {
        lastError_ = QStringLiteral("no device owned: cannot start RX");
        emit errorOccurred(lastError_);
        return false;
    }
    perir_stream *s = nullptr;
    if (!check(perir_stream_open(dev_, PERIR_DIR_RX, PERIR_FMT_CF32, set_.rateSps, &s), "RX stream open"))
        return false;
    if (!check(perir_stream_start(s), "RX stream start")) {
        perir_stream_close(s);
        return false;
    }
    rxStream_ = s;
    ring_.clear();
    streamDropped_ = 0;
    centreHz_ = set_.rxFreqHz;
    rateSps_ = set_.rateSps;
    resetAverage_ = true;
    spectrumPending_ = false;
    rxRun_ = true;
    rxThread_ = std::thread(&Radio::rxLoop, this);
    dspThread_ = std::thread(&Radio::dspLoop, this);
    emit rxRunningChanged(true);
    return true;
}

void Radio::stopRx()
{
    if (!rxStream_)
        return;
    rxRun_ = false;
    if (rxThread_.joinable())
        rxThread_.join();
    if (dspThread_.joinable())
        dspThread_.join();
    // the stream belongs to the RX thread while it runs; it has ended, so stop it here
    perir_stream_stop(rxStream_);
    perir_stream_close(rxStream_);
    rxStream_ = nullptr;
    emit rxRunningChanged(false);
}

void Radio::rxLoop()
{
    std::vector<std::complex<float>> buf(kRxChunk);
    while (rxRun_.load(std::memory_order_relaxed)) {
        std::size_t got = 0;
        perir_stream_meta meta{};
        perir_status st = perir_stream_read(rxStream_, buf.data(), buf.size(), &got, kRxTimeoutUs, &meta);
        if (got) {
            ring_.push(buf.data(), got);
            streamDropped_.store(meta.dropped_total, std::memory_order_relaxed);
        }
        if (st != PERIR_OK && st != PERIR_E_TIMEOUT) {
            const QString msg = QStringLiteral("RX stream: %1").arg(formatStatus(st));
            QMetaObject::invokeMethod(this, [this, msg] {
                stopRx();
                lastError_ = msg;
                emit errorOccurred(msg);
            }, Qt::QueuedConnection);
            return;
        }
    }
}

void Radio::dspLoop()
{
    dsp::Spectrum spec(kFftSize);
    spec.setAveraging(0.25f);
    std::vector<std::complex<float>> frame(kFftSize);
    std::vector<float> db;
    auto nextEmit = std::chrono::steady_clock::now() + kSpectrumPeriod;
    bool haveFrame = false;
    while (rxRun_.load(std::memory_order_relaxed)) {
        if (resetAverage_.exchange(false)) {
            spec.reset();
            haveFrame = false;
        }
        const std::size_t avail = ring_.available();
        if (avail >= kFftSize) {
            // always the newest samples: the display follows the stream, not the backlog
            if (avail > 2 * kFftSize)
                ring_.skip(avail - kFftSize);
            ring_.pop(frame.data(), kFftSize);
            spec.process(frame.data());
            haveFrame = true;
        }
        const auto now = std::chrono::steady_clock::now();
        if (haveFrame && now >= nextEmit) {
            nextEmit = now + kSpectrumPeriod;
            // one spectrum in flight at most; a slow GUI skips spectra instead of queueing them
            if (!spectrumPending_.exchange(true)) {
                spec.powerDb(db);
                QVector<float> out(int(db.size()));
                std::copy(db.begin(), db.end(), out.begin());
                const double centre = centreHz_.load(), rate = rateSps_.load();
                QMetaObject::invokeMethod(this, [this, out, centre, rate] { onSpectrum(out, centre, rate); },
                                          Qt::QueuedConnection);
            }
        }
        std::this_thread::sleep_for(kFramePeriod);
    }
}

void Radio::onSpectrum(QVector<float> db, double centre, double rate)
{
    spectrumPending_ = false;
    emit spectrumReady(db, centre, rate);
}

// ---------------------------------------------------------------- TX

bool Radio::startTx(const QString &path, IqFileFormat fmt)
{
    if (txRunning())
        return true;
    if (!dev_ || !owner_) {
        lastError_ = QStringLiteral("no device owned: cannot transmit");
        emit errorOccurred(lastError_);
        return false;
    }
    const QFileInfo fi(path);
    const qint64 bytesPerSample = fmt == IqFileFormat::CS16 ? 4 : 8;
    if (!fi.isFile() || fi.size() < bytesPerSample) {
        lastError_ = QStringLiteral("TX file %1 is missing or empty").arg(path);
        emit errorOccurred(lastError_);
        return false;
    }
    txAbort_ = false;
    txThread_ = std::thread(&Radio::txLoop, this, path, fmt, std::uint64_t(fi.size() / bytesPerSample), set_.rateSps);
    emit txRunningChanged(true);
    return true;
}

void Radio::requestStopTx()
{
    txAbort_ = true;    // txLoop closes the burst and onTxDone reports the stop
}

void Radio::stopTx()
{
    if (!txThread_.joinable())
        return;
    txAbort_ = true;
    txThread_.join();
    emit txRunningChanged(false);
}

void Radio::txLoop(QString path, IqFileFormat fmt, std::uint64_t total, double rate)
{
    const perir_format pf = fmt == IqFileFormat::CS16 ? PERIR_FMT_CS16 : PERIR_FMT_CF32;
    const std::size_t bps = fmt == IqFileFormat::CS16 ? 4 : 8;
    auto finish = [this](const QString &err) {
        QMetaObject::invokeMethod(this, [this, err] { onTxDone(err); }, Qt::QueuedConnection);
    };

    std::FILE *f = std::fopen(QFile::encodeName(path).constData(), "rb");
    if (!f) {
        finish(QStringLiteral("cannot open %1").arg(path));
        return;
    }
    perir_stream *s = nullptr;
    perir_status st = perir_stream_open(dev_, PERIR_DIR_TX, pf, rate, &s);
    if (st == PERIR_OK) {
        st = perir_stream_start(s);
        if (st != PERIR_OK) {
            perir_stream_close(s);
            s = nullptr;
        }
    }
    if (st != PERIR_OK) {
        std::fclose(f);
        finish(QStringLiteral("TX stream: %1").arg(formatStatus(st)));
        return;
    }

    std::vector<unsigned char> buf(kTxChunk * bps);
    std::uint64_t sent = 0;
    QString err;
    bool burstClosed = false;
    while (!txAbort_.load(std::memory_order_relaxed) && sent < total) {
        const std::size_t want = std::size_t(std::min<std::uint64_t>(kTxChunk, total - sent));
        const std::size_t n = std::fread(buf.data(), bps, want, f);
        if (n == 0) {
            err = QStringLiteral("read error in %1").arg(path);
            break;
        }
        const bool last = sent + n >= total;
        std::size_t done = 0;
        while (done < n && !txAbort_.load(std::memory_order_relaxed)) {
            std::size_t put = 0;
            st = perir_stream_write(s, buf.data() + done * bps, n - done, &put, kTxTimeoutUs,
                                    last ? PERIR_STREAM_END_BURST : 0u);
            done += put;
            if (st != PERIR_OK && st != PERIR_E_TIMEOUT) {
                err = QStringLiteral("TX write: %1").arg(formatStatus(st));
                break;
            }
        }
        if (!err.isEmpty())
            break;
        sent += done;
        if (last && done == n)
            burstClosed = true;
        const double frac = double(sent) / double(total);
        QMetaObject::invokeMethod(this, [this, frac] { emit txProgress(frac); }, Qt::QueuedConnection);
    }
    if (!burstClosed && err.isEmpty())
        perir_stream_write(s, nullptr, 0, nullptr, kTxTimeoutUs, PERIR_STREAM_END_BURST);  // aborted
    // stop waits until the FPGA took the whole burst, then closes TX (host-api.md 11)
    txStopping_ = true;
    st = perir_stream_stop(s);
    if (st != PERIR_OK && err.isEmpty())
        err = QStringLiteral("TX stop: %1").arg(formatStatus(st));
    perir_stream_close(s);
    txStopping_ = false;
    std::fclose(f);
    finish(err);
}

void Radio::onTxDone(QString error)
{
    // stopTx may already have joined the thread and reported the stop
    if (txThread_.joinable()) {
        txThread_.join();
        emit txRunningChanged(false);
    }
    if (!error.isEmpty()) {
        lastError_ = error;
        emit errorOccurred(error);
    }
}

} // namespace perir::core
