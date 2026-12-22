// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// Spectrum trace above a scrolling waterfall. New spectra are stored and drawn into the
// waterfall QImage when they arrive; a 25 fps timer repaints, so the painter never waits on the
// RX path and a burst of spectra costs one repaint.
#ifndef PERIR_UI_WATERFALL_HPP
#define PERIR_UI_WATERFALL_HPP

#include <QImage>
#include <QTimer>
#include <QVector>
#include <QWidget>

#include <array>
#include <vector>

namespace perir::ui {

class Waterfall : public QWidget {
    Q_OBJECT
public:
    explicit Waterfall(QWidget *parent = nullptr);

    void setLevels(float topDb, float rangeDb);
    // a message drawn over the plot ("No device", "RX stopped"); empty hides it
    void setMessage(const QString &message);
    // the axis while no spectra arrive
    void setTuning(double centreHz, double rateSps);

public slots:
    void addSpectrum(const QVector<float> &db, double centreHz, double rateSps);
    void clear();

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;

private:
    QRect spectrumRect() const;
    QRect waterfallRect() const;
    QRgb colour(float db) const;

    QImage fall_;
    std::vector<float> trace_;
    std::array<QRgb, 256> lut_{};
    float topDb_ = 0.0f, rangeDb_ = 120.0f;
    double centre_ = 0.0, rate_ = 0.0;
    QString message_;
    bool dirty_ = true;
    QTimer frameTimer_;
};

} // namespace perir::ui

#endif
