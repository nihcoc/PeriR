// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// Radio: one libperir session for the handheld UI (AGENTS.md rule 12: the UI reaches the
// hardware only through perir.h). Opens and acquires the device, runs perir_rf_init, applies
// settings, runs the RX stream in its own thread into a lock-free ring, computes spectra in a
// worker thread and plays IQ files on TX. Results, state and errors reach the GUI as Qt signals.
//
// Threads: the Radio object lives in the GUI thread and makes every control call there
// (libperir control calls are thread-safe). The RX thread only reads the stream and pushes
// into the ring; the spectrum worker only pops from the ring; the TX thread only writes its
// stream. Workers post to the GUI thread with queued calls, so painting never blocks them.
#ifndef PERIR_CORE_RADIO_HPP
#define PERIR_CORE_RADIO_HPP

#include "ring.hpp"

#include <perir.h>

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVector>

#include <atomic>
#include <complex>
#include <cstdint>
#include <functional>
#include <thread>

namespace perir::core {

struct RadioSettings {
    double rxFreqHz = 100.0e6;
    double rateSps = 25.0e6 / 12.0;   // 2.0833 MS/s, the PCIe minimum
    double bandwidthHz = 1.5e6;
    double rxGainDb = 30.0;
    int gainMode = PERIR_GAIN_MANUAL;
    double txFreqHz = 100.0e6;
    double txGainDb = 0.0;           // 89.75 dB - attenuation (host-api.md 11)
};

struct RadioStatus {
    bool valid = false;
    int ownerTransport = 0;          // 0 none, 1 PCIe, 2 USB
    bool ownerIsMe = false;
    int transport = 0;
    bool rxRunning = false, txRunning = false;
    std::uint64_t rxDropped = 0;     // RX_DROPPED (device)
    std::uint64_t streamDropped = 0; // sample-index gaps seen by this stream
    std::uint64_t ringDropped = 0;   // samples the spectrum worker could not take (display only)
    std::uint64_t txUnderrun = 0;
    std::uint32_t usbHcrc = 0, usbPcrc = 0, usbResync = 0, usbTimeout = 0;
    std::uint64_t hostFramesBad = 0;
    std::uint32_t dmaErrors = 0;
};

enum class IqFileFormat { CS16, CF32 };

class Radio : public QObject {
    Q_OBJECT
public:
    explicit Radio(QObject *parent = nullptr);
    ~Radio() override;

    // ---- device
    bool open(const QString &uri);   // open, acquire, rf_init; false leaves the "no device" state
    void close();
    bool isOpen() const { return dev_ != nullptr; }
    bool isOwner() const { return owner_; }
    QString uri() const { return uri_; }
    QString lastError() const { return lastError_; }
    const perir_caps &caps() const { return caps_; }   // valid while isOpen()

    // ---- settings (stored even with no device, applied when one is open)
    const RadioSettings &settings() const { return set_; }
    bool setRxFrequency(double hz);
    bool setSampleRate(double sps);   // stops and restarts a running RX stream
    bool setBandwidth(double hz);     // the same
    bool setRxGain(double db);        // limited to rxGainMax()
    double rxGainMax() const;         // at the current RX frequency; 73 dB with no device
    bool setGainMode(int mode);       // PERIR_GAIN_*
    bool hasGainUpdate() const;       // hybrid AGC can be used; true with no device
    bool gainUpdate(double *db);      // hybrid AGC: one gain change; db = the gain after it
    bool setTxFrequency(double hz);
    bool setTxGain(double db);
    bool applyAll();                  // push every stored setting to the device

    // ---- RX
    bool startRx();
    void stopRx();
    bool rxRunning() const { return rxStream_ != nullptr; }
    static constexpr std::size_t kFftSize = 2048;

    // ---- TX: play an interleaved I/Q file once, END_BURST after the last sample
    bool startTx(const QString &path, IqFileFormat fmt);
    void requestStopTx();                // returns at once; txRunningChanged(false) follows
    void stopTx();                       // waits for the TX thread
    bool txRunning() const { return txThread_.joinable(); }

signals:
    void deviceChanged(bool open, const QString &message);
    void settingsChanged();
    void rxRunningChanged(bool running);
    void txRunningChanged(bool running);
    void txProgress(double fraction);
    // dBFS, kFftSize bins from -fs/2 to +fs/2 around centreHz
    void spectrumReady(const QVector<float> &db, double centreHz, double rateSps);
    void statusUpdated(const perir::core::RadioStatus &status);
    void errorOccurred(const QString &message);

private:
    bool check(perir_status st, const char *what);
    bool restartRxAround(const std::function<bool()> &change);
    void rxLoop();
    void dspLoop();
    void txLoop(QString path, IqFileFormat fmt, std::uint64_t totalSamples, double rateSps);
    void onSpectrum(QVector<float> db, double centre, double rate);
    void onTxDone(QString error);
    void pollStatus();

    perir_device *dev_ = nullptr;
    bool owner_ = false;
    perir_caps caps_{};
    QString uri_, lastError_;
    RadioSettings set_;

    perir_stream *rxStream_ = nullptr;
    std::thread rxThread_, dspThread_;
    std::atomic<bool> rxRun_{false};
    std::atomic<bool> spectrumPending_{false};
    std::atomic<bool> resetAverage_{false};
    std::atomic<double> centreHz_{0.0};
    std::atomic<double> rateSps_{0.0};
    std::atomic<std::uint64_t> streamDropped_{0};
    SpscRing<std::complex<float>> ring_{1u << 18};

    std::thread txThread_;
    std::atomic<bool> txAbort_{false};
    std::atomic<bool> txStopping_{false};   // txLoop is inside perir_stream_stop

    QTimer statusTimer_;
};

QString formatStatus(perir_status st);

} // namespace perir::core

Q_DECLARE_METATYPE(perir::core::RadioStatus)

#endif
