// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// perir-ui [uri] [--fullscreen] [--screenshot <file>]
// The PeriR handheld UI. uri defaults to pcie:0 (the CM4); usb:<serial> works as well. Runs on
// an HDMI monitor or DSI panel with -platform eglfs (always full screen) and on a desktop, where
// --fullscreen or F11 fills the screen. --screenshot grabs the window
// (720x1280) into a PNG once it is laid out and exits.
#include "mainwindow.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QGuiApplication>
#include <QPixmap>
#include <QScreen>
#include <QTimer>

#include <cstdio>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("PeriR"));
    QApplication::setApplicationName(QStringLiteral("perir-ui"));

    QCommandLineParser cli;
    cli.setApplicationDescription(QStringLiteral("PeriR handheld SDR UI"));
    cli.addHelpOption();
    cli.addPositionalArgument(QStringLiteral("uri"), QStringLiteral("device URI (default pcie:0)"), QStringLiteral("[uri]"));
    QCommandLineOption shot(QStringLiteral("screenshot"),
                            QStringLiteral("save a 720x1280 picture of the window to <file> and exit"),
                            QStringLiteral("file"));
    cli.addOption(shot);
    QCommandLineOption full(QStringLiteral("fullscreen"), QStringLiteral("fill the screen (F11 switches)"));
    cli.addOption(full);
    cli.process(app);
    const QStringList pos = cli.positionalArguments();
    const QString uri = pos.isEmpty() ? QStringLiteral("pcie:0") : pos.first();

    perir::ui::MainWindow w(uri);
    const QString platform = QGuiApplication::platformName();
    const bool fullScreen = cli.isSet(full) || platform == QLatin1String("eglfs") || platform == QLatin1String("linuxfb");
    if (cli.isSet(shot)) {
        w.setFixedSize(720, 1280);
        w.show();
    } else {
        // no taller than the screen, less room for a title bar
        const QSize avail = QGuiApplication::primaryScreen()->availableGeometry().size() - QSize(0, 40);
        const QSize size = avail.width() > avail.height() ? QSize(1280, 720) : QSize(720, 1280);
        w.resize(size.boundedTo(avail));
        if (fullScreen)
            w.showFullScreen();
        else
            w.show();
    }
    // open the device once the window is up, so "Opening …" is visible
    QTimer::singleShot(0, &w, [&w] { w.connectDevice(); });

    if (cli.isSet(shot)) {
        const QString file = cli.value(shot);
        QTimer::singleShot(600, &w, [&w, file] {
            const bool ok = w.grab().save(file, "PNG");
            std::fprintf(ok ? stdout : stderr, "%s %s\n", ok ? "saved" : "could not save", qPrintable(file));
            QApplication::exit(ok ? 0 : 1);
        });
    }
    return app.exec();
}
