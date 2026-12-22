// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
#include "freqentry.hpp"

#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace perir::ui {

QString formatFrequency(double hz)
{
    // MHz with the kHz and Hz groups separated: 433.920 000 MHz
    const qint64 h = qint64(std::llround(hz));
    const qint64 mhz = h / 1000000, rest = h % 1000000;
    return QStringLiteral("%1.%2 %3 MHz")
        .arg(mhz)
        .arg(rest / 1000, 3, 10, QLatin1Char('0'))
        .arg(rest % 1000, 3, 10, QLatin1Char('0'));
}

// ---------------------------------------------------------------- keypad

FreqKeypad::FreqKeypad(const QString &title, double currentHz, const QString &initialText, QWidget *parent)
    : QDialog(parent), text_(initialText), current_(currentHz)
{
    setWindowTitle(title);
    setObjectName(QStringLiteral("keypad"));
    setModal(true);
    auto *v = new QVBoxLayout(this);
    v->setSpacing(8);
    auto *head = new QLabel(QStringLiteral("%1 — now %2").arg(title, formatFrequency(currentHz)));
    head->setObjectName(QStringLiteral("keypadTitle"));
    v->addWidget(head);
    display_ = new QLabel;
    display_->setObjectName(QStringLiteral("keypadDisplay"));
    display_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    display_->setMinimumHeight(80);
    v->addWidget(display_);

    auto *g = new QGridLayout;
    g->setSpacing(8);
    auto key = [this](const QString &t) {
        auto *b = new QPushButton(t);
        b->setFocusPolicy(Qt::NoFocus);
        b->setMinimumSize(120, 76);
        return b;
    };
    const char *digits[] = {"7", "8", "9", "4", "5", "6", "1", "2", "3"};
    for (int i = 0; i < 9; ++i) {
        auto *b = key(QString::fromLatin1(digits[i]));
        connect(b, &QPushButton::clicked, this, [this, b] { append(b->text()); });
        g->addWidget(b, i / 3, i % 3);
    }
    auto *dot = key(QStringLiteral("."));
    connect(dot, &QPushButton::clicked, this, [this] { append(QStringLiteral(".")); });
    g->addWidget(dot, 3, 0);
    auto *zero = key(QStringLiteral("0"));
    connect(zero, &QPushButton::clicked, this, [this] { append(QStringLiteral("0")); });
    g->addWidget(zero, 3, 1);
    auto *bs = key(QStringLiteral("⌫"));
    connect(bs, &QPushButton::clicked, this, &FreqKeypad::backspace);
    g->addWidget(bs, 3, 2);

    struct Unit { const char *name; double mult; };
    const Unit units[] = {{"GHz", 1e9}, {"MHz", 1e6}, {"kHz", 1e3}, {"Hz", 1.0}};
    for (int i = 0; i < 4; ++i) {
        auto *b = key(QString::fromLatin1(units[i].name));
        b->setObjectName(QStringLiteral("unitKey"));
        const double m = units[i].mult;
        connect(b, &QPushButton::clicked, this, [this, m] { commit(m); });
        g->addWidget(b, i, 3);
    }
    v->addLayout(g);
    auto *cancel = key(QStringLiteral("Cancel"));
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    v->addWidget(cancel);
    refresh();
}

bool FreqKeypad::getFrequency(QWidget *parent, const QString &title, double currentHz, double *hz,
                              const QString &initialText)
{
    FreqKeypad k(title, currentHz, initialText, parent);
    if (parent) {
        // cover the control half of the portrait screen; on a wide screen, bottom centre
        QWidget *top = parent->window();
        const int h = std::max(top->height() / 2 + 40, k.minimumSizeHint().height());
        k.setFixedSize(std::min(top->width(), 720), std::min(h, top->height()));
        k.move(top->mapToGlobal(QPoint((top->width() - k.width()) / 2, top->height() - k.height())));
    }
    if (k.exec() != QDialog::Accepted)
        return false;
    *hz = k.value();
    return true;
}

void FreqKeypad::append(const QString &s)
{
    if (s == QLatin1String(".") && text_.contains(QLatin1Char('.')))
        return;
    if (text_.size() >= 14)
        return;
    text_ += s;
    refresh();
}

void FreqKeypad::backspace()
{
    text_.chop(1);
    refresh();
}

void FreqKeypad::commit(double multiplier)
{
    bool ok = false;
    const double v = text_.toDouble(&ok);
    if (!ok || text_.isEmpty()) {
        reject();
        return;
    }
    value_ = v * multiplier;
    accept();
}

void FreqKeypad::refresh()
{
    display_->setText(text_.isEmpty() ? QStringLiteral("_") : text_);
}

void FreqKeypad::keyPressEvent(QKeyEvent *e)
{
    const QString t = e->text();
    if (t.size() == 1 && (t[0].isDigit() || t[0] == QLatin1Char('.'))) {
        append(t);
        return;
    }
    switch (e->key()) {
    case Qt::Key_Backspace: backspace(); return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_M: commit(1e6); return;
    case Qt::Key_G: commit(1e9); return;
    case Qt::Key_K: commit(1e3); return;
    case Qt::Key_H: commit(1.0); return;
    default: QDialog::keyPressEvent(e);
    }
}

// ---------------------------------------------------------------- read-out

FreqEntry::FreqEntry(const QString &title, QWidget *parent) : QPushButton(parent), title_(title)
{
    setFocusPolicy(Qt::NoFocus);
    connect(this, &QPushButton::clicked, this, [this] { openKeypad(); });
    setFrequency(hz_);
}

void FreqEntry::setFrequency(double hz)
{
    hz_ = hz;
    setText(formatFrequency(hz));
}

void FreqEntry::setRange(double minHz, double maxHz)
{
    min_ = minHz;
    max_ = maxHz;
}

void FreqEntry::step(double deltaHz)
{
    const double f = std::clamp(hz_ + deltaHz, min_, max_);
    if (f == hz_)
        return;
    setFrequency(f);
    emit frequencyEdited(f);
}

void FreqEntry::openKeypad(const QString &initialText)
{
    double f = 0.0;
    if (!FreqKeypad::getFrequency(this, title_, hz_, &f, initialText))
        return;
    f = std::clamp(f, min_, max_);
    setFrequency(f);
    emit frequencyEdited(f);
}

} // namespace perir::ui
