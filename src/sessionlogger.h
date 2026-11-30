#pragma once
#include <QString>
#include <QFile>
#include <QElapsedTimer>
#include <QJsonObject>

class SessionLogger {
public:
    SessionLogger();
    ~SessionLogger();

    bool start();
    void log(const QString &type, const QJsonObject &data = QJsonObject());
    void finish();
    bool active() const { return m_active; }
    QString path() const { return m_path; }

private:
    QFile m_file;
    QString m_path;
    QElapsedTimer m_timer;
    bool m_active = false;
};
