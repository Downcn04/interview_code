#pragma once
#include <QObject>
#include <QString>
#include <QTimer>

class TurnAssembler : public QObject {
    Q_OBJECT
public:
    TurnAssembler(int fastMs, int normalMs, int maxWaitMs, QObject *parent = nullptr);

    void push(const QString &finalText);
    void flush();

signals:
    void questionReady(const QString &text);

private:
    void onFast();
    void onNormal();
    bool looksComplete(const QString &text) const;
    void emitAndClear();

    int m_fastMs;
    int m_normalMs;
    int m_maxWaitMs;
    QTimer m_fast;
    QTimer m_normal;
    QTimer m_maxWait;
    QString m_buffer;
};
