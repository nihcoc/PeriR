// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
#include "mainwindow.hpp"

#include "freqentry.hpp"
#include "waterfall.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyle>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace perir::ui {

namespace {

constexpr int kControlsHeight = 640;   // bottom half of 1280
constexpr int kSideMin = 600, kSideMax = 720;   // width of the controls beside the spectrum

const double kSteps[] = {1.0, 10.0, 100.0, 1e3, 10e3, 100e3, 1e6, 10e6};

QString stepName(double hz)
{
    if (hz >= 1e6)
        return QStringLiteral("%1 MHz").arg(hz / 1e6);
    if (hz >= 1e3)
        return QStringLiteral("%1 kHz").arg(hz / 1e3);
    return QStringLiteral("%1 Hz").arg(hz);
}

// rates offered; the list is cut to the device's caps once one is open. 25/12 MHz is the PCIe
// minimum without the AD9364 FIR (host-api.md 11); the lower ones are USB (CIC) rates.
const double kRates[] = {250e3, 500e3, 1e6, 25e6 / 12.0, 2.5e6, 4e6, 5e6, 8e6, 10e6, 15.36e6,
                         20e6, 30.72e6, 40e6, 56e6, 61.44e6};
const double kBandwidths[] = {200e3, 500e3, 1e6, 1.5e6, 2e6, 5e6, 10e6, 20e6, 28e6, 40e6, 56e6};

QString rateName(double sps)
{
    return QStringLiteral("%1 MS/s").arg(sps / 1e6, 0, 'g', 6);
}

QString bwName(double hz)
{
    return hz >= 1e6 ? QStringLiteral("%1 MHz").arg(hz / 1e6) : QStringLiteral("%1 kHz").arg(hz / 1e3);
}

QPushButton *touchButton(const QString &text, const char *name = nullptr)
{
    auto *b = new QPushButton(text);
    b->setFocusPolicy(Qt::NoFocus);
    if (name)
        b->setObjectName(QString::fromLatin1(name));
    return b;
}

void selectNearest(QComboBox *c, double value)
{
    int best = -1;
    double bestErr = 0.0;
    for (int i = 0; i < c->count(); ++i) {
        const double err = std::fabs(c->itemData(i).toDouble() - value);
        if (best < 0 || err < bestErr) {
            best = i;
            bestErr = err;
        }
    }
    if (best >= 0)
        c->setCurrentIndex(best);
}

const char *kStyle = R"(
QWidget { background: #11161c; color: #e6eaee; font-size: 22px; }
QPushButton { background: #263241; border: 1px solid #3a4a5c; border-radius: 8px; padding: 4px 10px; }
QPushButton:pressed { background: #3d5470; }
QPushButton:disabled, QComboBox:disabled, QSlider:disabled { color: #5b6672; background: #1a2129; }
QPushButton#rxFreq { font-size: 46px; font-weight: bold; color: #7fd4ff; background: #0b1016; }
QPushButton#txFreq { font-size: 26px; color: #ffb27f; background: #0b1016; }
QPushButton#rxOn { background: #1f6f3a; font-weight: bold; }
QPushButton#rxOff { background: #2f4f2f; font-weight: bold; }
QPushButton#txOn { background: #a32222; font-weight: bold; }
QPushButton#txOff { background: #5a2a2a; font-weight: bold; }
QPushButton:focus, QComboBox:focus { border: 3px solid #ffd35a; }
QComboBox { background: #263241; border: 1px solid #3a4a5c; border-radius: 8px; padding: 4px 10px; min-height: 48px; }
QComboBox QAbstractItemView { background: #1c252f; font-size: 26px; selection-background-color: #3d5470; }
QComboBox QAbstractItemView::item { min-height: 56px; }
QSlider::groove:horizontal { height: 10px; background: #2b3846; border-radius: 5px; }
QSlider::handle:horizontal { width: 44px; margin: -18px 0; background: #7fd4ff; border-radius: 10px; }
QLabel#banner { border-radius: 8px; padding: 4px 12px; font-size: 20px; }
QLabel#status { font-size: 17px; color: #9aa6b2; }
QFrame#txBox { border: 1px solid #5a3a3a; border-radius: 10px; }
QLabel#sectionTag { font-size: 18px; color: #ffb27f; font-weight: bold; }
QDialog#keypad { background: #161d25; border-top: 2px solid #3a4a5c; }
QLabel#keypadTitle { font-size: 20px; color: #9aa6b2; }
QLabel#keypadDisplay { font-size: 48px; font-weight: bold; color: #7fd4ff; background: #0b1016; border-radius: 8px; padding: 0 16px; }
QPushButton#unitKey { background: #2f4a63; font-weight: bold; }
)";

} // namespace

MainWindow::MainWindow(const QString &uri, QWidget *parent)
    : QWidget(parent), uri_(uri), settings_(QStringLiteral("PeriR"), QStringLiteral("perir-ui"))
{
    setWindowTitle(QStringLiteral("PeriR"));
    setStyleSheet(QString::fromLatin1(kStyle));
    main_ = new QBoxLayout(QBoxLayout::TopToBottom, this);
    main_->setContentsMargins(0, 0, 0, 0);
    main_->setSpacing(0);
    fall_ = new Waterfall;
    main_->addWidget(fall_, 1);
    controls_ = buildControls();
    main_->addWidget(controls_);

    // Tab order. TabFocus: a mouse click leaves the focus, and so the tuning keys, on the window.
    QWidget *prev = nullptr;
    for (QWidget *w : std::initializer_list<QWidget *>{stepSize_, rate_, bw_, agc_, gainUpdate_, connectButton_, txFreq_,
                                                         txGainDown_, txGainUp_, txFile_, txFormat_, txButton_}) {
        w->setFocusPolicy(Qt::TabFocus);
        if (prev)
            setTabOrder(prev, w);
        prev = w;
    }
    setFocusPolicy(Qt::StrongFocus);
    setFocus();

    bannerTimer_.setSingleShot(true);
    connect(&bannerTimer_, &QTimer::timeout, this, [this] {
        if (!radio_.isOpen())
            return;   // the "no device" notice stays
        banner_->setText(QString());
        banner_->setStyleSheet(QString());
    });

    connect(&radio_, &core::Radio::spectrumReady, fall_, &Waterfall::addSpectrum);
    connect(&radio_, &core::Radio::errorOccurred, this, &MainWindow::showError);
    connect(&radio_, &core::Radio::statusUpdated, this, &MainWindow::onStatus);
    connect(&radio_, &core::Radio::settingsChanged, this, &MainWindow::syncFromRadio);
    connect(&radio_, &core::Radio::deviceChanged, this, [this](bool open, const QString &msg) {
        if (!open)
            showInfo(msg);
        else if (!radio_.isOwner() || !radio_.lastError().isEmpty())
            showError(msg);
        else
            showInfo(msg);
        fillRateAndBandwidth();
        updateEnabled();
    });
    connect(&radio_, &core::Radio::rxRunningChanged, this, [this](bool) { updateEnabled(); });
    connect(&radio_, &core::Radio::txRunningChanged, this, [this](bool) { updateEnabled(); });
    connect(&radio_, &core::Radio::txProgress, this, [this](double f) {
        if (txButton_->isEnabled())
            txButton_->setText(QStringLiteral("STOP TX %1%").arg(int(f * 100.0)));
    });

    qApp->installEventFilter(this);
    loadSettings();
    fillRateAndBandwidth();
    syncFromRadio();
    updateEnabled();
}

MainWindow::~MainWindow()
{
    qApp->removeEventFilter(this);
}

QWidget *MainWindow::buildControls()
{
    auto *w = new QWidget;
    w->setFixedHeight(kControlsHeight);
    auto *v = new QVBoxLayout(w);
    v->setContentsMargins(10, 8, 10, 8);
    v->setSpacing(8);

    banner_ = new QLabel;
    banner_->setObjectName(QStringLiteral("banner"));
    banner_->setFixedHeight(44);
    banner_->setWordWrap(true);
    v->addWidget(banner_);

    rxFreq_ = new FreqEntry(QStringLiteral("RX frequency"));
    rxFreq_->setObjectName(QStringLiteral("rxFreq"));
    rxFreq_->setFixedHeight(84);
    connect(rxFreq_, &FreqEntry::frequencyEdited, this, [this](double hz) {
        radio_.setRxFrequency(hz);
        saveSettings();
    });
    v->addWidget(rxFreq_);

    auto *steps = new QHBoxLayout;
    stepDown_ = touchButton(QStringLiteral("◀  −"));
    stepSize_ = touchButton(QString());
    stepUp_ = touchButton(QStringLiteral("+  ▶"));
    for (auto *b : {stepDown_, stepSize_, stepUp_})
        b->setFixedHeight(58);
    connect(stepDown_, &QPushButton::clicked, this, [this] { tuneSteps(-1); });
    connect(stepUp_, &QPushButton::clicked, this, [this] { tuneSteps(1); });
    connect(stepSize_, &QPushButton::clicked, this, [this] {
        stepIndex_ = (stepIndex_ + 1) % int(std::size(kSteps));
        stepSize_->setText(QStringLiteral("Step %1").arg(stepName(kSteps[stepIndex_])));
        saveSettings();
    });
    steps->addWidget(stepDown_, 1);
    steps->addWidget(stepSize_, 1);
    steps->addWidget(stepUp_, 1);
    v->addLayout(steps);

    auto *rates = new QHBoxLayout;
    rate_ = new QComboBox;
    bw_ = new QComboBox;
    for (auto *c : {rate_, bw_}) {
        c->setFocusPolicy(Qt::NoFocus);
        c->setFixedHeight(58);
    }
    rates->addWidget(new QLabel(QStringLiteral("Rate")));
    rates->addWidget(rate_, 3);
    rates->addSpacing(8);
    rates->addWidget(new QLabel(QStringLiteral("BW")));
    rates->addWidget(bw_, 2);
    connect(rate_, QOverload<int>::of(&QComboBox::activated), this, [this](int i) {
        radio_.setSampleRate(rate_->itemData(i).toDouble());
        fall_->clear();
        saveSettings();
    });
    connect(bw_, QOverload<int>::of(&QComboBox::activated), this, [this](int i) {
        radio_.setBandwidth(bw_->itemData(i).toDouble());
        saveSettings();
    });
    v->addLayout(rates);

    auto *gains = new QHBoxLayout;
    gainDown_ = touchButton(QStringLiteral("−"));
    gainUp_ = touchButton(QStringLiteral("+"));
    for (auto *b : {gainDown_, gainUp_})
        b->setFixedSize(64, 58);
    gain_ = new QSlider(Qt::Horizontal);
    gain_->setRange(0, 73);      // the widest; syncFromRadio sets the range for the frequency
    gain_->setFocusPolicy(Qt::NoFocus);
    gain_->setFixedHeight(58);
    gainLabel_ = new QLabel;
    gainLabel_->setFixedWidth(110);
    gainLabel_->setAlignment(Qt::AlignCenter);
    agc_ = new QComboBox;
    agc_->setFocusPolicy(Qt::NoFocus);
    agc_->setFixedHeight(58);
    agc_->addItem(QStringLiteral("Manual"), PERIR_GAIN_MANUAL);
    agc_->addItem(QStringLiteral("AGC fast"), PERIR_GAIN_AGC_FAST);
    agc_->addItem(QStringLiteral("AGC slow"), PERIR_GAIN_AGC_SLOW);
    agc_->addItem(QStringLiteral("AGC hybrid"), PERIR_GAIN_AGC_HYBRID);
    // hybrid AGC moves the gain by one step per request; holding the button repeats it
    gainUpdate_ = touchButton(QStringLiteral("Update"));
    gainUpdate_->setObjectName(QStringLiteral("gainUpdate"));
    gainUpdate_->setFixedSize(110, 58);
    gainUpdate_->setAutoRepeat(true);
    gainUpdate_->setAutoRepeatInterval(50);
    gainUpdate_->hide();
    connect(gainUpdate_, &QPushButton::clicked, this, [this] {
        double db = 0.0;
        if (radio_.gainUpdate(&db))
            gainLabel_->setText(QStringLiteral("%1 dB").arg(db, 0, 'f', 0));
    });
    connect(gainDown_, &QPushButton::clicked, this, [this] { changeGain(-1.0); });
    connect(gainUp_, &QPushButton::clicked, this, [this] { changeGain(1.0); });
    connect(gain_, &QSlider::valueChanged, this, [this](int db) {
        gainLabel_->setText(QStringLiteral("%1 dB").arg(db));
        if (!syncing_)
            radio_.setRxGain(db);
    });
    connect(gain_, &QSlider::sliderReleased, this, [this] { saveSettings(); });
    connect(agc_, QOverload<int>::of(&QComboBox::activated), this, [this](int i) {
        radio_.setGainMode(agc_->itemData(i).toInt());
        updateEnabled();
        saveSettings();
    });
    gains->addWidget(gainDown_);
    gains->addWidget(gain_, 1);
    gains->addWidget(gainUp_);
    gains->addWidget(gainLabel_);
    gains->addWidget(agc_);
    gains->addWidget(gainUpdate_);
    v->addLayout(gains);

    auto *rx = new QHBoxLayout;
    rxButton_ = touchButton(QStringLiteral("RX START"), "rxOff");
    rxButton_->setFixedHeight(64);
    connectButton_ = touchButton(QStringLiteral("Connect"));
    connectButton_->setFixedSize(180, 64);
    connect(rxButton_, &QPushButton::clicked, this, &MainWindow::toggleRx);
    connect(connectButton_, &QPushButton::clicked, this, &MainWindow::connectDevice);
    rx->addWidget(rxButton_, 1);
    rx->addWidget(connectButton_);
    v->addLayout(rx);

    auto *txBox = new QFrame;
    txBox->setObjectName(QStringLiteral("txBox"));
    auto *tg = new QGridLayout(txBox);
    tg->setContentsMargins(8, 8, 8, 8);
    tg->setHorizontalSpacing(8);
    tg->setVerticalSpacing(6);
    auto *tag = new QLabel(QStringLiteral("TX"));
    tag->setObjectName(QStringLiteral("sectionTag"));
    txFreq_ = new FreqEntry(QStringLiteral("TX frequency"));
    txFreq_->setObjectName(QStringLiteral("txFreq"));
    txFreq_->setFixedHeight(56);
    connect(txFreq_, &FreqEntry::frequencyEdited, this, [this](double hz) {
        radio_.setTxFrequency(hz);
        saveSettings();
    });
    txGainDown_ = touchButton(QStringLiteral("−"));
    txGainUp_ = touchButton(QStringLiteral("+"));
    for (auto *b : {txGainDown_, txGainUp_})
        b->setFixedSize(64, 56);
    txGainLabel_ = new QLabel;
    txGainLabel_->setAlignment(Qt::AlignCenter);
    txGainLabel_->setFixedWidth(120);
    auto txGainStep = [this](double d) {
        radio_.setTxGain(std::clamp(radio_.settings().txGainDb + d, 0.0, 89.75));
        saveSettings();
    };
    connect(txGainDown_, &QPushButton::clicked, this, [txGainStep] { txGainStep(-1.0); });
    connect(txGainUp_, &QPushButton::clicked, this, [txGainStep] { txGainStep(1.0); });
    txFile_ = touchButton(QStringLiteral("IQ file…"));
    txFile_->setFixedHeight(56);
    connect(txFile_, &QPushButton::clicked, this, &MainWindow::chooseTxFile);
    txFormat_ = new QComboBox;
    txFormat_->setFocusPolicy(Qt::NoFocus);
    txFormat_->setFixedHeight(56);
    txFormat_->addItem(QStringLiteral("CS16"), int(core::IqFileFormat::CS16));
    txFormat_->addItem(QStringLiteral("CF32"), int(core::IqFileFormat::CF32));
    connect(txFormat_, QOverload<int>::of(&QComboBox::activated), this, [this](int) { saveSettings(); });
    txButton_ = touchButton(QStringLiteral("TRANSMIT"), "txOff");
    txButton_->setFixedHeight(56);
    connect(txButton_, &QPushButton::clicked, this, &MainWindow::toggleTx);

    tg->addWidget(tag, 0, 0);
    tg->addWidget(txFreq_, 0, 1, 1, 2);
    auto *tgain = new QHBoxLayout;
    tgain->addWidget(txGainDown_);
    tgain->addWidget(txGainLabel_);
    tgain->addWidget(txGainUp_);
    tg->addLayout(tgain, 0, 3);
    tg->addWidget(txFile_, 1, 0, 1, 2);
    tg->addWidget(txFormat_, 1, 2);
    tg->addWidget(txButton_, 1, 3);
    tg->setColumnStretch(1, 2);
    tg->setColumnStretch(2, 1);
    tg->setColumnStretch(3, 2);
    v->addWidget(txBox);

    status1_ = new QLabel;
    status2_ = new QLabel;
    for (auto *l : {status1_, status2_})
        l->setObjectName(QStringLiteral("status"));
    v->addWidget(status1_);
    v->addWidget(status2_);
    v->addStretch(1);
    onStatus(core::RadioStatus{});
    return w;
}

// ---------------------------------------------------------------- settings

void MainWindow::loadSettings()
{
    const core::RadioSettings d;
    radio_.setRxFrequency(settings_.value(QStringLiteral("rx/frequency"), d.rxFreqHz).toDouble());
    radio_.setSampleRate(settings_.value(QStringLiteral("rx/rate"), d.rateSps).toDouble());
    radio_.setBandwidth(settings_.value(QStringLiteral("rx/bandwidth"), d.bandwidthHz).toDouble());
    radio_.setRxGain(settings_.value(QStringLiteral("rx/gain"), d.rxGainDb).toDouble());
    // a mode this version does not know becomes the default
    const int gainMode = settings_.value(QStringLiteral("rx/gainMode"), d.gainMode).toInt();
    radio_.setGainMode(agc_->findData(gainMode) >= 0 ? gainMode : d.gainMode);
    radio_.setTxFrequency(settings_.value(QStringLiteral("tx/frequency"), d.txFreqHz).toDouble());
    radio_.setTxGain(settings_.value(QStringLiteral("tx/gain"), d.txGainDb).toDouble());
    stepIndex_ = std::clamp(settings_.value(QStringLiteral("ui/step"), 5).toInt(), 0, int(std::size(kSteps)) - 1);
    stepSize_->setText(QStringLiteral("Step %1").arg(stepName(kSteps[stepIndex_])));
    txPath_ = settings_.value(QStringLiteral("tx/file")).toString();
    if (!txPath_.isEmpty())
        txFile_->setText(QFileInfo(txPath_).fileName());
    txFormat_->setCurrentIndex(std::clamp(settings_.value(QStringLiteral("tx/format"), 0).toInt(), 0, 1));
}

void MainWindow::saveSettings()
{
    const core::RadioSettings &s = radio_.settings();
    settings_.setValue(QStringLiteral("rx/frequency"), s.rxFreqHz);
    settings_.setValue(QStringLiteral("rx/rate"), s.rateSps);
    settings_.setValue(QStringLiteral("rx/bandwidth"), s.bandwidthHz);
    settings_.setValue(QStringLiteral("rx/gain"), s.rxGainDb);
    settings_.setValue(QStringLiteral("rx/gainMode"), s.gainMode);
    settings_.setValue(QStringLiteral("tx/frequency"), s.txFreqHz);
    settings_.setValue(QStringLiteral("tx/gain"), s.txGainDb);
    settings_.setValue(QStringLiteral("tx/file"), txPath_);
    settings_.setValue(QStringLiteral("tx/format"), txFormat_->currentIndex());
    settings_.setValue(QStringLiteral("ui/step"), stepIndex_);
}

void MainWindow::fillRateAndBandwidth()
{
    const bool haveCaps = radio_.isOpen();
    const perir_caps &c = radio_.caps();
    {
        const QSignalBlocker b(rate_);
        rate_->clear();
        for (double r : kRates)
            if (!haveCaps || (r >= c.rx_rate_min * 0.999 && r <= c.rx_rate_max * 1.001))
                rate_->addItem(rateName(r), r);
    }
    {
        const QSignalBlocker b(bw_);
        bw_->clear();
        for (double h : kBandwidths)
            if (!haveCaps || (h >= c.bw_min * 0.999 && h <= c.bw_max * 1.001))
                bw_->addItem(bwName(h), h);
    }
    {
        const QSignalBlocker b(agc_);
        const int i = agc_->findData(PERIR_GAIN_AGC_HYBRID);
        if (radio_.hasGainUpdate() && i < 0)
            agc_->addItem(QStringLiteral("AGC hybrid"), PERIR_GAIN_AGC_HYBRID);
        else if (!radio_.hasGainUpdate() && i >= 0)
            agc_->removeItem(i);
    }
    if (haveCaps) {
        rxFreq_->setRange(c.rx_freq_min, c.rx_freq_max);
        txFreq_->setRange(c.tx_freq_min, c.tx_freq_max);
    }
    syncFromRadio();
}

void MainWindow::syncFromRadio()
{
    const core::RadioSettings &s = radio_.settings();
    syncing_ = true;
    rxFreq_->setFrequency(s.rxFreqHz);
    txFreq_->setFrequency(s.txFreqHz);
    {
        const QSignalBlocker b1(rate_), b2(bw_), b3(agc_);
        selectNearest(rate_, s.rateSps);
        selectNearest(bw_, s.bandwidthHz);
        agc_->setCurrentIndex(std::max(0, agc_->findData(s.gainMode)));
    }
    gain_->setRange(0, int(radio_.rxGainMax()));
    gain_->setValue(int(std::lround(s.rxGainDb)));
    gainLabel_->setText(QStringLiteral("%1 dB").arg(gain_->value()));
    txGainLabel_->setText(QStringLiteral("%1 dB").arg(s.txGainDb, 0, 'f', 2));
    syncing_ = false;
    fall_->setTuning(s.rxFreqHz, s.rateSps);
}

void MainWindow::updateEnabled()
{
    const bool own = radio_.isOpen() && radio_.isOwner();
    const bool rx = radio_.rxRunning(), tx = radio_.txRunning();
    for (QWidget *w : std::initializer_list<QWidget *>{rxFreq_, stepDown_, stepUp_, rate_, bw_, agc_, txFreq_,
                                                         txGainDown_, txGainUp_, txFile_, txFormat_})
        w->setEnabled(own);
    const bool manual = agc_->currentData().toInt() == PERIR_GAIN_MANUAL;
    gainUpdate_->setVisible(agc_->currentData().toInt() == PERIR_GAIN_AGC_HYBRID);
    gainUpdate_->setEnabled(own);
    for (QWidget *w : std::initializer_list<QWidget *>{gain_, gainDown_, gainUp_})
        w->setEnabled(own && manual);
    rate_->setEnabled(own && !tx);
    bw_->setEnabled(own && !tx);
    txFormat_->setEnabled(own && !tx);
    txFile_->setEnabled(own && !tx);

    rxButton_->setEnabled(own);
    rxButton_->setText(rx ? QStringLiteral("RX STOP") : QStringLiteral("RX START"));
    rxButton_->setObjectName(rx ? QStringLiteral("rxOn") : QStringLiteral("rxOff"));
    txButton_->setEnabled(own && (tx || !txPath_.isEmpty()));
    txButton_->setText(tx ? QStringLiteral("STOP TX") : QStringLiteral("TRANSMIT"));
    txButton_->setObjectName(tx ? QStringLiteral("txOn") : QStringLiteral("txOff"));
    for (QWidget *w : std::initializer_list<QWidget *>{rxButton_, txButton_}) {
        w->style()->unpolish(w);
        w->style()->polish(w);
    }
    connectButton_->setText(radio_.isOpen() ? QStringLiteral("Reconnect") : QStringLiteral("Connect"));

    if (!radio_.isOpen())
        fall_->setMessage(QStringLiteral("No device\n%1").arg(uri_));
    else if (!own)
        fall_->setMessage(QStringLiteral("Read-only: board owned elsewhere"));
    else if (!rx)
        fall_->setMessage(QStringLiteral("RX stopped"));
    else
        fall_->setMessage(QString());
}

// ---------------------------------------------------------------- actions

void MainWindow::connectDevice()
{
    showInfo(QStringLiteral("Opening %1 …").arg(uri_));
    radio_.open(uri_);
}

void MainWindow::showError(const QString &msg)
{
    banner_->setStyleSheet(QStringLiteral("background: #7a1d1d; color: #fff;"));
    banner_->setText(msg);
    bannerTimer_.start(8000);
}

void MainWindow::showInfo(const QString &msg)
{
    const bool noDevice = !radio_.isOpen();
    banner_->setStyleSheet(noDevice ? QStringLiteral("background: #6b5212; color: #fff;")
                                    : QStringLiteral("background: #1d3a5a; color: #fff;"));
    banner_->setText(msg);
    if (noDevice)
        bannerTimer_.stop();
    else
        bannerTimer_.start(4000);
}

void MainWindow::tuneSteps(int steps)
{
    if (!rxFreq_->isEnabled())
        return;
    rxFreq_->step(double(steps) * kSteps[stepIndex_]);
}

void MainWindow::changeGain(double delta)
{
    if (!gain_->isEnabled())
        return;
    gain_->setValue(gain_->value() + int(delta));
    saveSettings();
}

void MainWindow::toggleRx()
{
    if (radio_.rxRunning())
        radio_.stopRx();
    else {
        fall_->clear();
        radio_.startRx();
    }
}

void MainWindow::toggleTx()
{
    if (radio_.txRunning()) {
        txButton_->setText(QStringLiteral("STOPPING …"));
        txButton_->setEnabled(false);     // updateEnabled restores it when the burst has ended
        radio_.requestStopTx();
        return;
    }
    const auto fmt = core::IqFileFormat(txFormat_->currentData().toInt());
    radio_.startTx(txPath_, fmt);
}

void MainWindow::chooseTxFile()
{
    const QString start = txPath_.isEmpty() ? QDir::homePath() : QFileInfo(txPath_).absolutePath();
    const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("IQ file to transmit"), start,
                                                   QStringLiteral("IQ files (*.cs16 *.cf32 *.iq *.raw *.bin);;All files (*)"),
                                                   nullptr, QFileDialog::DontUseNativeDialog);
    if (f.isEmpty())
        return;
    txPath_ = f;
    txFile_->setText(QFileInfo(f).fileName());
    if (f.endsWith(QLatin1String(".cf32"), Qt::CaseInsensitive))
        txFormat_->setCurrentIndex(1);
    else if (f.endsWith(QLatin1String(".cs16"), Qt::CaseInsensitive))
        txFormat_->setCurrentIndex(0);
    saveSettings();
    updateEnabled();
}

void MainWindow::onStatus(const core::RadioStatus &s)
{
    auto transportName = [](int t) {
        return t == PERIR_TRANSPORT_PCIE ? QStringLiteral("PCIe")
             : t == PERIR_TRANSPORT_USB  ? QStringLiteral("USB")
                                         : QStringLiteral("—");
    };
    if (!radio_.isOpen()) {
        status1_->setText(QStringLiteral("Owner —   Transport —   %1: no device").arg(uri_));
        status2_->setText(QStringLiteral("Dropped —   Underruns —   USB errors —"));
        return;
    }
    QString owner;
    if (!s.valid)
        owner = QStringLiteral("?");
    else if (s.ownerTransport == 0)
        owner = QStringLiteral("none");
    else
        owner = QStringLiteral("%1 (%2)").arg(s.ownerIsMe ? QStringLiteral("this UI") : QStringLiteral("other"),
                                              transportName(s.ownerTransport));
    status1_->setText(QStringLiteral("Owner %1   Transport %2   RX %3   TX %4")
                          .arg(owner, transportName(s.transport), s.rxRunning ? QStringLiteral("on") : QStringLiteral("off"),
                               s.txRunning ? QStringLiteral("on") : QStringLiteral("off")));
    QString usb = s.transport == PERIR_TRANSPORT_USB
                      ? QStringLiteral("USB err hcrc %1 pcrc %2 resync %3 tmo %4 bad %5")
                            .arg(s.usbHcrc).arg(s.usbPcrc).arg(s.usbResync).arg(s.usbTimeout).arg(s.hostFramesBad)
                      : QStringLiteral("DMA err %1").arg(s.dmaErrors);
    status2_->setText(QStringLiteral("Dropped %1 dev / %2 stream   Underruns %3   %4")
                          .arg(s.rxDropped).arg(s.streamDropped).arg(s.txUnderrun).arg(usb));
}

// ---------------------------------------------------------------- layout and keys

void MainWindow::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    const bool wide = width() > height();
    if (wide)
        controls_->setFixedWidth(std::clamp(width() * 3 / 8, kSideMin, kSideMax));
    if (wide == (main_->direction() == QBoxLayout::LeftToRight))
        return;
    if (!wide) {
        controls_->setMinimumWidth(0);
        controls_->setMaximumWidth(QWIDGETSIZE_MAX);
    }
    main_->setAlignment(controls_, wide ? Qt::AlignTop : Qt::Alignment());
    main_->setDirection(wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
}

// Keys for the control that has the focus; false = not used, the window's own keys apply.
bool MainWindow::controlKey(QKeyEvent *k)
{
    const bool enter = k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter;
    if (k->key() == Qt::Key_Escape) {
        setFocus();
        return true;
    }
    if (!enter && k->key() != Qt::Key_Space)
        return false;
    QWidget *f = focusWidget();
    if (auto *c = qobject_cast<QComboBox *>(f)) {
        c->showPopup();
        return true;
    }
    auto *b = qobject_cast<QPushButton *>(f);
    if (!b)
        return false;
    if (k->isAutoRepeat() && b != gainUpdate_)
        return true;
    // one stray key must never switch the transmitter on; stopping takes one key
    if (b == txButton_ && !radio_.txRunning() && !(enter && (k->modifiers() & Qt::ControlModifier))) {
        showInfo(QStringLiteral("Press Ctrl+Enter to transmit"));
        return true;
    }
    b->click();
    return true;
}

bool MainWindow::eventFilter(QObject *obj, QEvent *ev)
{
    if (ev->type() != QEvent::KeyPress)
        return QWidget::eventFilter(obj, ev);
    auto *w = qobject_cast<QWidget *>(obj);
    if (!w || w->window() != this || QApplication::activeModalWidget() || QApplication::activePopupWidget())
        return QWidget::eventFilter(obj, ev);
    auto *k = static_cast<QKeyEvent *>(ev);
    if (k->key() == Qt::Key_Q && (k->modifiers() & Qt::ControlModifier)) {
        close();
        return true;
    }
    if (controlKey(k))
        return true;
    if ((k->key() == Qt::Key_Up || k->key() == Qt::Key_Down) && qobject_cast<QComboBox *>(focusWidget()))
        return QWidget::eventFilter(obj, ev);   // changes the list
    switch (k->key()) {
    case Qt::Key_F11: setWindowState(windowState() ^ Qt::WindowFullScreen); return true;
    case Qt::Key_Left: tuneSteps(-1); return true;
    case Qt::Key_Right: tuneSteps(1); return true;
    case Qt::Key_Down: tuneSteps(-10); return true;
    case Qt::Key_Up: tuneSteps(10); return true;
    case Qt::Key_Plus:
    case Qt::Key_Equal: changeGain(1.0); return true;
    case Qt::Key_Minus:
    case Qt::Key_Underscore: changeGain(-1.0); return true;
    case Qt::Key_Space:
        if (rxButton_->isEnabled())
            toggleRx();
        return true;
    default: break;
    }
    const QString t = k->text();
    if (t.size() == 1 && (t[0].isDigit() || t[0] == QLatin1Char('.')) && rxFreq_->isEnabled()) {
        rxFreq_->openKeypad(t);
        return true;
    }
    return QWidget::eventFilter(obj, ev);
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    saveSettings();
    radio_.close();
    e->accept();
}

} // namespace perir::ui
