// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// Frequency entry for the touch screen: a large read-out that opens an on-screen keypad when
// tapped, and the keypad dialog itself (digits, decimal point, backspace, unit keys commit).
#ifndef PERIR_UI_FREQENTRY_HPP
#define PERIR_UI_FREQENTRY_HPP

#include <QDialog>
#include <QPushButton>

class QLabel;

namespace perir::ui {

QString formatFrequency(double hz);   // "433.920 000 MHz"

class FreqKeypad : public QDialog {
    Q_OBJECT
public:
    FreqKeypad(const QString &title, double currentHz, const QString &initialText, QWidget *parent = nullptr);
    double value() const { return value_; }

    // true and *hz set when the user committed a value
    static bool getFrequency(QWidget *parent, const QString &title, double currentHz, double *hz,
                             const QString &initialText = QString());

protected:
    void keyPressEvent(QKeyEvent *e) override;

private:
    void append(const QString &s);
    void backspace();
    void commit(double multiplier);
    void refresh();

    QLabel *display_ = nullptr;
    QString text_;
    double current_ = 0.0;
    double value_ = 0.0;
};

class FreqEntry : public QPushButton {
    Q_OBJECT
public:
    explicit FreqEntry(const QString &title, QWidget *parent = nullptr);

    double frequency() const { return hz_; }
    void setFrequency(double hz);
    void setRange(double minHz, double maxHz);
    void step(double deltaHz);                  // clamps, emits frequencyEdited
    void openKeypad(const QString &initialText = QString());

signals:
    void frequencyEdited(double hz);

private:
    QString title_;
    double hz_ = 0.0;
    double min_ = 70.0e6, max_ = 6000.0e6;
};

} // namespace perir::ui

#endif
