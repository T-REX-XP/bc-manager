#include "startupgate.hpp"

StartupGate::StartupGate(QObject *parent, int minimumMs, int maximumMs) : QObject(parent),
    m_minimum(minimumMs), m_maximum(maximumMs), m_started(false), m_revealed(false) {
    Q_ASSERT(minimumMs >= 0 && maximumMs >= minimumMs);
    m_timer.setSingleShot(true);
    connect(&m_timer, SIGNAL(timeout()), this, SLOT(reveal()));
}
void StartupGate::start() {
    if (m_started) return;
    m_started = true; m_clock.start(); m_timer.start(m_maximum);
}
void StartupGate::finish() {
    if (!m_started || m_revealed) return;
    reveal();
}
void StartupGate::reveal() {
    if (!m_started || m_revealed) return;
    qint64 remaining = m_minimum - m_clock.elapsed();
    if (remaining > 0) { m_timer.start(int(remaining)); return; }
    m_revealed = true; m_timer.stop(); emit revealed();
}
