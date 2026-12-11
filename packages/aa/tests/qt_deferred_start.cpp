/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
/* Standalone Qt5 test: no vendor objects, hooks or device access. */
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QThread>
#include <QTimer>
#include <cstdio>

struct Result {
    int calls = 0;
    int pongs = 0;
    bool pong_on_main_thread = true;
    qint64 pong_at_ms = -1;
    bool on_main_thread = true;
    qint64 at_ms = -1;
};

class StartReceiver : public QObject {
    Q_OBJECT
public:
    StartReceiver(Result &result, const QElapsedTimer &clock)
        : result(result), clock(clock) {}

    void request(int delay, bool enabled) {
        if (!enabled || armed || QThread::currentThread() != thread()) return;
        armed = true;
        active = true;
        deadline = clock.elapsed() + delay;
        if (!QMetaObject::invokeMethod(this, "ping", Qt::QueuedConnection)) active = false;
    }

    void cancel() { active = false; }

public slots:
    void ping() {
        if (!active) return;
        ++result.pongs;
        result.pong_on_main_thread = QThread::currentThread() == QCoreApplication::instance()->thread();
        result.pong_at_ms = clock.elapsed();
        if (!result.pong_on_main_thread) return;
        QTimer::singleShot(qMax<qint64>(0, deadline - clock.elapsed()), this, SLOT(onStartAAPInterface()));
    }

    void onStartAAPInterface() {
        if (!active || result.pongs != 1) return;
        active = false;
        ++result.calls;
        result.on_main_thread = QThread::currentThread() == QCoreApplication::instance()->thread();
        result.at_ms = clock.elapsed();
    }

private:
    Result &result;
    const QElapsedTimer &clock;
    bool armed = false;
    bool active = false;
    qint64 deadline = 0;
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QElapsedTimer clock;
    clock.start();
    constexpr int defer_ms = 80; // Shortened stand-in for the car startup guard.
    Result live, disabled, destroyed, cancelled;
    StartReceiver receiver(live, clock), inert(disabled, clock), abortable(cancelled, clock);
    receiver.request(defer_ms, true);
    receiver.request(defer_ms, true);
    inert.request(defer_ms, false);
    abortable.request(defer_ms, true);
    QTimer::singleShot(20, &abortable, [&abortable] { abortable.cancel(); });
    {
        StartReceiver transient(destroyed, clock);
        transient.request(defer_ms, true);
    }
    if (live.calls || live.pongs || disabled.calls || destroyed.calls || cancelled.calls) return 1;
    QEventLoop loop;
    QTimer::singleShot(400, &loop, SLOT(quit()));
    loop.exec();
    if (live.calls != 1 || !live.on_main_thread || live.at_ms < defer_ms - 5 ||
        live.pongs != 1 || !live.pong_on_main_thread || live.pong_at_ms > live.at_ms ||
        disabled.calls || disabled.pongs || destroyed.calls || destroyed.pongs ||
        cancelled.pongs != 1 || cancelled.calls) return 1;
    std::printf("PASS: queued Qt5 pong on main thread (%lld ms), one start (%lld ms); disabled, cancelled and destroyed receivers did not start\n",
                static_cast<long long>(live.pong_at_ms), static_cast<long long>(live.at_ms));
    return 0;
}

#include "qt_deferred_start.moc"
