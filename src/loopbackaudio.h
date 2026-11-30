#pragma once
#include <QObject>
#include <QByteArray>
#include <QVector>
#include <QStringList>
#include <QTimer>

class LoopbackAudio : public QObject {
    Q_OBJECT
public:
    explicit LoopbackAudio(QObject *parent = nullptr);
    ~LoopbackAudio() override;

    bool start(const QString &deviceName = QString());
    void stop();
    bool running() const { return m_running; }

    static QStringList listRenderDevices();

signals:
    void pcmReady(const QByteArray &pcm);
    void errorOccurred(const QString &error);

private:
    void poll();

    void *m_enumerator = nullptr;
    void *m_device = nullptr;
    void *m_client = nullptr;
    void *m_capture = nullptr;
    void *m_format = nullptr;

    int m_sampleRate = 48000;
    int m_channels = 2;
    int m_bits = 32;
    bool m_isFloat = true;

    QVector<float> m_mono;
    double m_resamplePos = 0.0;

    QTimer m_timer;
    bool m_running = false;
    bool m_comInit = false;
};
