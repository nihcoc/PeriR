// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
#include "waterfall.hpp"

#include "../dsp/spectrum.hpp"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace perir::ui {

namespace {
constexpr int kAxisHeight = 28;
constexpr int kSpectrumShare = 38;   // percent of the height for the trace
}

Waterfall::Waterfall(QWidget *parent) : QWidget(parent)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
    // black - blue - cyan - yellow - red - white
    const QColor stops[] = {QColor(0, 0, 0), QColor(0, 0, 140), QColor(0, 160, 220),
                            QColor(240, 230, 0), QColor(230, 30, 0), QColor(255, 255, 255)};
    const int nstops = int(sizeof(stops) / sizeof(stops[0]));
    for (int i = 0; i < 256; ++i) {
        const double pos = double(i) / 255.0 * (nstops - 1);
        const int k = std::min(int(pos), nstops - 2);
        const double f = pos - k;
        const QColor &a = stops[k], &b = stops[k + 1];
        lut_[size_t(i)] = qRgb(int(a.red() + (b.red() - a.red()) * f), int(a.green() + (b.green() - a.green()) * f),
                               int(a.blue() + (b.blue() - a.blue()) * f));
    }
    frameTimer_.setInterval(40);   // 25 fps
    connect(&frameTimer_, &QTimer::timeout, this, [this] {
        if (dirty_) {
            dirty_ = false;
            update();
        }
    });
    frameTimer_.start();
}

void Waterfall::setLevels(float topDb, float rangeDb)
{
    topDb_ = topDb;
    rangeDb_ = std::max(rangeDb, 10.0f);
    dirty_ = true;
}

void Waterfall::setMessage(const QString &message)
{
    message_ = message;
    dirty_ = true;
}

void Waterfall::setTuning(double centreHz, double rateSps)
{
    centre_ = centreHz;
    rate_ = rateSps;
    dirty_ = true;
}

QRect Waterfall::spectrumRect() const
{
    return QRect(0, 0, width(), height() * kSpectrumShare / 100);
}

QRect Waterfall::waterfallRect() const
{
    const QRect s = spectrumRect();
    return QRect(0, s.bottom() + 1 + kAxisHeight, width(), height() - s.height() - kAxisHeight);
}

void Waterfall::resizeEvent(QResizeEvent *)
{
    const QRect w = waterfallRect();
    fall_ = QImage(std::max(w.width(), 1), std::max(w.height(), 1), QImage::Format_RGB32);
    fall_.fill(Qt::black);
    trace_.clear();
    dirty_ = true;
}

QRgb Waterfall::colour(float db) const
{
    const float t = (db - (topDb_ - rangeDb_)) / rangeDb_;
    const int i = std::clamp(int(t * 255.0f), 0, 255);
    return lut_[size_t(i)];
}

void Waterfall::clear()
{
    fall_.fill(Qt::black);
    trace_.clear();
    dirty_ = true;
}

void Waterfall::addSpectrum(const QVector<float> &db, double centreHz, double rateSps)
{
    if (centreHz != centre_ || rateSps != rate_) {
        centre_ = centreHz;
        rate_ = rateSps;
    }
    std::vector<float> in(db.begin(), db.end());
    dsp::Spectrum::reduce(in, size_t(fall_.width()), trace_);
    // scroll down one line and draw the newest at the top
    const int bpl = fall_.bytesPerLine();
    if (fall_.height() > 1)
        std::memmove(fall_.bits() + bpl, fall_.bits(), size_t(bpl) * size_t(fall_.height() - 1));
    auto *line = reinterpret_cast<QRgb *>(fall_.scanLine(0));
    for (int x = 0; x < fall_.width(); ++x)
        line[x] = colour(trace_[size_t(x)]);
    dirty_ = true;
}

void Waterfall::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const QRect sr = spectrumRect();
    const QRect wr = waterfallRect();
    const QRect ar(0, sr.bottom() + 1, width(), kAxisHeight);
    p.fillRect(sr, QColor(8, 12, 18));
    p.fillRect(ar, QColor(20, 24, 30));

    // level grid every 20 dB
    QFont small = font();
    small.setPixelSize(15);
    p.setFont(small);
    p.setPen(QColor(50, 60, 70));
    for (float lvl = std::floor(topDb_ / 20.0f) * 20.0f; lvl > topDb_ - rangeDb_; lvl -= 20.0f) {
        const int y = sr.top() + int((topDb_ - lvl) / rangeDb_ * float(sr.height()));
        p.setPen(QColor(45, 55, 65));
        p.drawLine(0, y, width(), y);
        p.setPen(QColor(120, 130, 140));
        p.drawText(4, y - 3, QStringLiteral("%1 dB").arg(int(lvl)));
    }

    // frequency axis: centre and +/- quarter and half of the rate
    p.setPen(QColor(170, 180, 190));
    for (int i = 0; i <= 4; ++i) {
        const int x = width() * i / 4;
        p.setPen(QColor(45, 55, 65));
        p.drawLine(x, sr.top(), x, sr.bottom());
        if (rate_ <= 0.0)
            continue;
        const double f = centre_ + (double(i) - 2.0) * rate_ / 4.0;
        const QString label = QString::number(f / 1e6, 'f', 3);
        p.setPen(QColor(170, 180, 190));
        const int tw = p.fontMetrics().horizontalAdvance(label);
        const int tx = std::clamp(x - tw / 2, 2, width() - tw - 2);
        p.drawText(tx, ar.top() + 19, label);
    }

    if (!trace_.empty()) {
        QPainterPath path;
        const float h = float(sr.height());
        for (size_t x = 0; x < trace_.size(); ++x) {
            const float y = std::clamp((topDb_ - trace_[x]) / rangeDb_, 0.0f, 1.0f) * h + float(sr.top());
            if (x == 0)
                path.moveTo(0, double(y));
            else
                path.lineTo(double(x), double(y));
        }
        QPainterPath fill = path;
        fill.lineTo(double(trace_.size() - 1), sr.bottom());
        fill.lineTo(0, sr.bottom());
        fill.closeSubpath();
        p.fillPath(fill, QColor(40, 160, 255, 50));
        p.setPen(QPen(QColor(90, 200, 255), 1.5));
        p.drawPath(path);
    }

    p.drawImage(wr.topLeft(), fall_);

    if (!message_.isEmpty()) {
        QFont big = font();
        big.setPixelSize(30);
        big.setBold(true);
        p.setFont(big);
        p.setPen(QColor(230, 235, 240));
        const QRect box = rect().adjusted(40, 0, -40, 0);
        p.fillRect(QRect(0, height() / 2 - 50, width(), 100), QColor(0, 0, 0, 160));
        p.drawText(box, Qt::AlignCenter | Qt::TextWordWrap, message_);
    }
}

} // namespace perir::ui
