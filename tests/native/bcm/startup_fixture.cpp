#include "startupgate.hpp"
#include <QCoreApplication>
#include <QSignalSpy>
#include <cstdio>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc != 2) return 2;
    StartupGate gate(0, 25, 90);
    QSignalSpy shown(&gate, SIGNAL(revealed()));
    QObject::connect(&gate, SIGNAL(revealed()), &app, SLOT(quit()));
    QTimer::singleShot(2000, &app, SLOT(quit()));
    QElapsedTimer elapsed; elapsed.start();
    gate.finish(); // A result received before presentation starts is harmless.
    gate.start();
    if (QString::fromLatin1(argv[1]) != "slow") QTimer::singleShot(0, &gate, SLOT(finish()));
    app.exec();
    qint64 duration = elapsed.elapsed();
    if (shown.count() != 1 || duration < 25 || duration > 1000) return 1;
    if (QString::fromLatin1(argv[1]) == "slow" && duration < 65) return 1;
    gate.finish(); gate.start(); QCoreApplication::processEvents();
    if (shown.count() != 1) return 1; // Refresh/resume cannot replay cold-start branding.
    printf("startup %s revealed once after %lld ms\n", argv[1], static_cast<long long>(duration));
    return 0;
}
