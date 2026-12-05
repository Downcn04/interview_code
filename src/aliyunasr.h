#pragma once
#include "asrbackend.h"

#include <QString>
#include <QVector>
#include <QByteArray>
#include <QTimer>

class QAudioSource;
class QIODevice;
class QWebSocket;
class QJsonObject;
class LoopbackAudio;

namespace AliyunToken {
QString fetch(const QString &akId, const QString &akSecret,
              const QString &region, QString *error, int timeoutMs = 8000);
}

class AliyunAsr : public AsrBackend {
    Q_OBJECT
public:
    AliyunAsr(const QString &appKey,
              const QString &akId,
              const QString &akSecret,
              const QString &region,
              const QString &token,
              const QString &wsUrl,
              const QString &audioSource = QStringLiteral("mic"),
              const QString &audioInput = QString(),
              const QString &loopbackDevice = QString(),
              QObject *parent = nullptr);
    ~AliyunAsr() override;

    bool start() override;
    void stop() override;
    bool running() const override { return m_running; }

private:
    void beginConnect(const QString &token);
    void scheduleReconnect();
    void onDisconnected();
    void onConnected();
    void onTextMessage(const QString &message);
    void handleAudio();
    void handleLoopbackPcm(const QByteArray &pcm);
    void sendAudio(const QByteArray &pcm);
    void sendJson(const QJsonObject &obj);

    QString m_appKey;
    QString m_akId;
    QString m_akSecret;
    QString m_region;
    QString m_token;
    QString m_wsUrl;
    QString m_audioSource;
    QString m_audioInput;
    QString m_loopbackDevice;

    QWebSocket *m_ws = nullptr;
    QAudioSource *m_source = nullptr;
    QIODevice *m_io = nullptr;
    LoopbackAudio *m_loopback = nullptr;

    bool m_running = false;
    bool m_started = false;
    bool m_userStopped = false;
    int m_reconnectAttempts = 0;
    QTimer m_reconnectTimer;
    QTimer m_heartbeat;
    QString m_taskId;

    QByteArray m_pending;
    int m_sourceRate = 16000;
    int m_sourceChannels = 1;
    QVector<float> m_mono;
    double m_resamplePos = 0.0;
};
