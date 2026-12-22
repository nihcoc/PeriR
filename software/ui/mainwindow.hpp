// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// The PeriR window. Wider than tall (HDMI monitor): spectrum and waterfall on the left, controls on
// the right. Otherwise (720x1280 portrait): spectrum on top, controls below. Keys: Left/Right tune
// one step, Up/Down ten steps, +/- RX gain, Space RX start/stop, a digit opens the keypad, F11 full
// screen, Ctrl+Q quits. Tab goes through the other controls and Esc leaves them; on a control, Space
// or Enter uses it, and Up/Down change a list. Starting a transmission takes Ctrl+Enter.
#ifndef PERIR_UI_MAINWINDOW_HPP
#define PERIR_UI_MAINWINDOW_HPP

#include "../core/radio.hpp"

#include <QSettings>
#include <QTimer>
#include <QWidget>

class QBoxLayout;
class QComboBox;
class QKeyEvent;
class QLabel;
class QPushButton;
class QSlider;

namespace perir::ui {

class FreqEntry;
class Waterfall;

class MainWindow : public QWidget {
    Q_OBJECT
public:
    explicit MainWindow(const QString &uri, QWidget *parent = nullptr);
    ~MainWindow() override;

    void connectDevice();

protected:
    bool eventFilter(QObject *obj, QEvent *ev) override;
    void closeEvent(QCloseEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;

private:
    QWidget *buildControls();
    bool controlKey(QKeyEvent *k);
    void loadSettings();
    void saveSettings();
    void fillRateAndBandwidth();
    void syncFromRadio();
    void updateEnabled();
    void showError(const QString &msg);
    void showInfo(const QString &msg);
    void tuneSteps(int steps);
    void changeGain(double delta);
    void toggleRx();
    void toggleTx();
    void chooseTxFile();
    void onStatus(const perir::core::RadioStatus &s);

    QString uri_;
    core::Radio radio_;
    QSettings settings_;

    QBoxLayout *main_ = nullptr;
    Waterfall *fall_ = nullptr;
    QWidget *controls_ = nullptr;
    QLabel *banner_ = nullptr;
    QTimer bannerTimer_;
    FreqEntry *rxFreq_ = nullptr;
    QPushButton *stepDown_ = nullptr, *stepUp_ = nullptr, *stepSize_ = nullptr;
    QComboBox *rate_ = nullptr, *bw_ = nullptr;
    QPushButton *gainDown_ = nullptr, *gainUp_ = nullptr;
    QSlider *gain_ = nullptr;
    QLabel *gainLabel_ = nullptr;
    QComboBox *agc_ = nullptr;
    QPushButton *gainUpdate_ = nullptr;   // hybrid AGC only
    QPushButton *rxButton_ = nullptr, *connectButton_ = nullptr;
    FreqEntry *txFreq_ = nullptr;
    QPushButton *txGainDown_ = nullptr, *txGainUp_ = nullptr;
    QLabel *txGainLabel_ = nullptr;
    QPushButton *txFile_ = nullptr, *txButton_ = nullptr;
    QComboBox *txFormat_ = nullptr;
    QLabel *status1_ = nullptr, *status2_ = nullptr;

    QString txPath_;
    int stepIndex_ = 4;
    bool syncing_ = false;
};

} // namespace perir::ui

#endif
