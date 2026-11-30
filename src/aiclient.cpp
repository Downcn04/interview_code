#include "aiclient.h"

#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUrl>
#include <QEventLoop>
#include <QTimer>

AIClient::AIClient(const QString &baseUrl, const QString &apiKey, const QString &model,
                   const QString &systemPrompt, int historyTurns, QObject *parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this))
    , m_baseUrl(baseUrl)
    , m_apiKey(apiKey)
    , m_model(model)
    , m_systemPrompt(systemPrompt)
    , m_maxTurns(qBound(0, historyTurns, 50))
{
}

void AIClient::ask(const QString &text, const QString &context)
{
    const QString t = text.trimmed();
    if (t.isEmpty())
        return;

    if (m_busy) {
        m_queue.append(Queued{t, context});
        while (m_queue.size() > 8)
            m_queue.removeFirst();
        return;
    }

    m_busy = true;
    send(t, context);
}

void AIClient::startNext()
{
    if (m_queue.isEmpty())
        return;
    const Queued next = m_queue.takeFirst();
    m_busy = true;
    send(next.text, next.context);
}

void AIClient::finishTurn(const QString &user, const QString &assistant)
{
    if (m_maxTurns <= 0)
        return;
    m_history.append(Turn{user, assistant});
    while (m_history.size() > m_maxTurns)
        m_history.removeFirst();
}

void AIClient::resetMemory()
{
    m_history.clear();
    m_summary.clear();
    m_queue.clear();
}

void AIClient::summarizeOldest()
{
    if (m_history.isEmpty())
        return;

    const int chunk = qMin(4, static_cast<int>(m_history.size()));
    QString convo;
    for (int i = 0; i < chunk; ++i) {
        const Turn &t = m_history.at(i);
        convo += QStringLiteral("用户：") + t.user
               + QStringLiteral("\n助手：") + t.assistant + QStringLiteral("\n");
    }

    const QString prompt = QStringLiteral(
        "你是对话摘要器。把【已有摘要】和【新增对话】合并成简洁要点，保留已确认的事实、决策、结论、未决问题；去掉寒暄和重复。200字以内，只输出摘要。");
    const QString input = QStringLiteral("【已有摘要】\n")
        + (m_summary.isEmpty() ? QStringLiteral("无") : m_summary)
        + QStringLiteral("\n\n【新增对话】\n") + convo;

    AIClient summer(m_baseUrl, m_apiKey, m_model, prompt, 0);
    summer.setTemperature(0.0);

    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);

    bool finished = false;
    bool ok = false;
    QString reply;
    QObject::connect(&summer, &AIClient::answered, &loop, [&](const QString &r) {
        reply = r;
        ok = true;
        finished = true;
        loop.quit();
    });
    QObject::connect(&summer, &AIClient::failed, &loop, [&](const QString &) {
        ok = false;
        finished = true;
        loop.quit();
    });

    summer.ask(input);
    if (!finished) {
        timer.start(30000);
        loop.exec();
    }

    if (ok && !reply.trimmed().isEmpty()) {
        m_summary = reply.trimmed();
        if (m_summary.size() > 800)
            m_summary = m_summary.left(800);
        for (int i = 0; i < chunk && !m_history.isEmpty(); ++i)
            m_history.removeFirst();
    } else if (!m_history.isEmpty()) {
        m_history.removeFirst();
    }
}

void AIClient::send(const QString &text, const QString &context)
{
    if (m_apiKey.trimmed().isEmpty()) {
        const QString reply =
            QStringLiteral("（未配置 API Key，模拟回答）你刚才说：「%1」。").arg(text);
        finishTurn(text, reply);
        emit answered(reply);
        m_busy = false;
        startNext();
        return;
    }

    if (m_maxTurns > 0 && m_history.size() >= m_maxTurns)
        summarizeOldest();

    QJsonArray msgs;

    QJsonObject sys;
    sys.insert("role", "system");
    QString sysContent = m_systemPrompt;
    if (!m_baseContext.isEmpty())
        sysContent += QStringLiteral("\n\n") + m_baseContext;
    if (!context.isEmpty())
        sysContent += QStringLiteral("\n\n") + context;
    if (!m_summary.isEmpty())
        sysContent += QStringLiteral("\n\n【对话摘要】\n") + m_summary;
    sys.insert("content", sysContent);
    msgs.append(sys);

    for (const Turn &turn : m_history) {
        QJsonObject u;
        u.insert("role", "user");
        u.insert("content", turn.user);
        msgs.append(u);

        QJsonObject a;
        a.insert("role", "assistant");
        a.insert("content", turn.assistant);
        msgs.append(a);
    }

    QJsonObject usr;
    usr.insert("role", "user");
    usr.insert("content", text);
    msgs.append(usr);

    QJsonObject body;
    body.insert("model", m_model);
    body.insert("messages", msgs);
    body.insert("temperature", m_temperature);
    if (m_jsonMode) {
        QJsonObject rf;
        rf.insert(QStringLiteral("type"), QStringLiteral("json_object"));
        body.insert(QStringLiteral("response_format"), rf);
    }

    QNetworkRequest req{QUrl(m_baseUrl)};
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Authorization", ("Bearer " + m_apiKey).toUtf8());

    QNetworkReply *reply = m_nam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, text]() {
        reply->deleteLater();
        m_busy = false;

        if (reply->error() != QNetworkReply::NoError) {
            emit failed(reply->errorString());
            startNext();
            return;
        }

        const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
        m_lastUsage = doc.object().value(QStringLiteral("usage")).toObject();
        const QJsonArray choices = doc.object().value("choices").toArray();
        if (choices.isEmpty()) {
            emit failed(QStringLiteral("AI 返回为空"));
            startNext();
            return;
        }
        const QString content = choices.at(0).toObject()
                                    .value("message").toObject()
                                    .value("content").toString();
        finishTurn(text, content);
        emit answered(content);
        startNext();
    });
}
