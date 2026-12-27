#ifndef BCM_STARTUPGATE_HPP
#define BCM_STARTUPGATE_HPP
#include <QObject>
#include <QElapsedTimer>
#include <QTimer>

// A cold-start presentation only: initialization runs independently, and a
// slow network cannot keep the package page hidden beyond the maximum.
class StartupGate : public QObject {
    Q_OBJECT
public:
    explicit StartupGate(QObject *parent = 0, int minimumMs = 750, int maximumMs = 1500);
public slots:
    void start();
    void finish();
signals:
    void revealed();
private slots:
    void reveal();
private:
    QTimer m_timer;
    QElapsedTimer m_clock;
    int m_minimum, m_maximum;
    bool m_started, m_revealed;
};
#endif
