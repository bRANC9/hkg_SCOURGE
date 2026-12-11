/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
/* Public Qt APIs only. Build against guest QtCore and run in the VM. */
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QMetaObject>
#include <QTimer>
#include <cstdio>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QElapsedTimer clock;
    QEventLoop ping;
    QTimer watchdog;
    watchdog.setSingleShot(true);
    QObject::connect(&watchdog, SIGNAL(timeout()), &ping, SLOT(quit()));
    watchdog.start(1000);
    clock.start();
    if (!QMetaObject::invokeMethod(&ping, "quit", Qt::QueuedConnection)) return 1;
    ping.exec();
    if (!watchdog.isActive()) return 2;
    watchdog.stop();
    const auto pong_ms = clock.elapsed();

    QEventLoop deferred;
    clock.restart();
    QTimer::singleShot(5000, &deferred, SLOT(quit()));
    deferred.exec();
    const auto start_ms = clock.elapsed();
    if (start_ms < 4500 || start_ms > 7500) {
        std::printf("QT_NATIVE_TIMING_FAIL version=%s pong_ms=%lld delayed_slot_ms=%lld\n",
                    qVersion(), static_cast<long long>(pong_ms), static_cast<long long>(start_ms));
        return 3;
    }
    std::printf("QT_NATIVE_PASS version=%s pong_ms=%lld delayed_slot_ms=%lld\n",
                qVersion(), static_cast<long long>(pong_ms), static_cast<long long>(start_ms));
    return 0;
}
