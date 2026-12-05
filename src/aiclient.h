#pragma once
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QJsonObject>

class QNetworkAccessManager;

class AIClient : public QObject {
    Q_OBJECT
public:
    AIClient(const QString &baseUrl, const QString &apiKey, const QString &model,
             const QString &systemPrompt, int historyTokenBudget = 6000,
             QObject *parent = nullptr);

    void ask(const QString &text, const QString &context = QString());
    QJsonObject lastUsage() const { return m_lastUsage; }
    void setTemperature(double t) { m_temperature = t; }
    void setJsonMode(bool on) { m_jsonMode = on; }
    int pendingCount() const { return m_queue.size(); }
    void resetMemory();

signals:
    void answered(const QString &reply);
    void failed(const QString &error);

private:
    struct Turn {
        QString user;
        QString assistant;
    };

    struct Queued {
        QString text;
        QString context;
    };

    void send(const QString &text, const QString &context);
    void startNext();
    void finishTurn(const QString &user, const QString &assistant);
    void scheduleCompressionIfNeeded();
    void startCompression();
    int memoryTokens() const;

    QNetworkAccessManager *m_nam;
    QString m_baseUrl;
    QString m_apiKey;
    QString m_model;
    QString m_systemPrompt;
    int m_tokenBudget = 6000;

    QVector<Turn> m_history;
    QString m_summary;
    QVector<Queued> m_queue;
    bool m_compressing = false;
    int m_compressionSerial = 0;
    bool m_busy = false;
    QJsonObject m_lastUsage;
    double m_temperature = 0.7;
    bool m_jsonMode = false;
};
