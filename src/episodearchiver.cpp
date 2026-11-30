#include "episodearchiver.h"

#include "aiclient.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>
#include <QEventLoop>
#include <QTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QStringList>

#include <cstdio>

static QString projectRootDir()
{
    const QString appDir = QCoreApplication::applicationDirPath();
    if (QFileInfo::exists(appDir + "/../CMakeLists.txt"))
        return QDir::cleanPath(appDir + "/..");
    if (QFileInfo::exists(QDir::currentPath() + "/CMakeLists.txt"))
        return QDir::cleanPath(QDir::currentPath());
    return QDir::cleanPath(appDir + "/..");
}

EpisodeArchiver::EpisodeArchiver(const Config &cfg)
    : m_cfg(cfg)
{
}

bool EpisodeArchiver::archive(const QString &sessionPath)
{
    QFile f(sessionPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        std::fprintf(stderr, "Cannot open session: %s\n", sessionPath.toUtf8().constData());
        return false;
    }

    QStringList questions;
    QStringList answers;
    int errors = 0;
    qint64 durationMs = 0;
    QString startTs;

    while (!f.atEnd()) {
        const QByteArray line = f.readLine().trimmed();
        if (line.isEmpty())
            continue;
        const QJsonObject o = QJsonDocument::fromJson(line).object();
        const QString type = o.value(QStringLiteral("type")).toString();
        if (type == QStringLiteral("question")) {
            questions.append(o.value(QStringLiteral("text")).toString());
        } else if (type == QStringLiteral("answer")) {
            answers.append(o.value(QStringLiteral("text")).toString());
        } else if (type == QStringLiteral("error")) {
            ++errors;
        } else if (type == QStringLiteral("session_start")) {
            startTs = o.value(QStringLiteral("ts")).toString();
        } else if (type == QStringLiteral("session_end")) {
            durationMs = static_cast<qint64>(o.value(QStringLiteral("elapsedMs")).toDouble());
        }
    }
    f.close();

    const int n = qMin(static_cast<int>(questions.size()), static_cast<int>(answers.size()));
    if (n <= 0) {
        std::printf("No Q/A in session, skip episode.\n");
        return false;
    }

    QString transcript;
    for (int i = 0; i < n; ++i) {
        if (transcript.size() > 12000)
            break;
        transcript += QStringLiteral("【问题】") + questions.at(i)
                    + QStringLiteral("\n【回答】") + answers.at(i) + QStringLiteral("\n\n");
    }

    const QString sys = QStringLiteral(
        "你是面试复盘助手。阅读这次会话的问题和回答，输出一个 JSON："
        "{\"topics\":[\"主题1\"],\"summary\":\"200字以内的总结\","
        "\"weak_points\":[\"暴露的弱项\"],\"open_questions\":[\"未解决的问题\"]}。"
        "只输出 JSON。weak_points 2-5 条，open_questions 0-3 条。");

    AIClient ai(m_cfg.aiBaseUrl, m_cfg.aiApiKey, m_cfg.aiModel, sys, 0);
    ai.setTemperature(0.0);
    ai.setJsonMode(true);

    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);

    bool finished = false;
    bool ok = false;
    QString reply;
    QObject::connect(&ai, &AIClient::answered, &loop, [&](const QString &r) {
        reply = r;
        ok = true;
        finished = true;
        loop.quit();
    });
    QObject::connect(&ai, &AIClient::failed, &loop, [&](const QString &) {
        ok = false;
        finished = true;
        loop.quit();
    });

    ai.ask(transcript);
    if (!finished) {
        timer.start(30000);
        loop.exec();
    }

    QJsonObject result;
    if (ok) {
        const int a = reply.indexOf(QLatin1Char('{'));
        const int b = reply.lastIndexOf(QLatin1Char('}'));
        if (a >= 0 && b > a) {
            QJsonParseError pe;
            const QJsonDocument d = QJsonDocument::fromJson(reply.mid(a, b - a + 1).toUtf8(), &pe);
            if (pe.error == QJsonParseError::NoError && d.isObject())
                result = d.object();
        }
    }

    const QString id = QFileInfo(sessionPath).completeBaseName();
    QJsonObject ep;
    ep.insert(QStringLiteral("id"), id);
    ep.insert(QStringLiteral("date"),
              startTs.isEmpty() ? QDateTime::currentDateTime().toString(Qt::ISODate) : startTs);
    ep.insert(QStringLiteral("session_file"), QFileInfo(sessionPath).fileName());

    QJsonObject stats;
    stats.insert(QStringLiteral("questions"), n);
    stats.insert(QStringLiteral("errors"), errors);
    stats.insert(QStringLiteral("durationMs"), static_cast<double>(durationMs));
    ep.insert(QStringLiteral("stats"), stats);

    ep.insert(QStringLiteral("topics"), result.value(QStringLiteral("topics")));
    QString summary = result.value(QStringLiteral("summary")).toString();
    if (summary.isEmpty())
        summary = QStringLiteral("会话已归档（自动摘要失败或为空）");
    ep.insert(QStringLiteral("summary"), summary);
    ep.insert(QStringLiteral("weak_points"), result.value(QStringLiteral("weak_points")));
    ep.insert(QStringLiteral("open_questions"), result.value(QStringLiteral("open_questions")));

    const QString dir = projectRootDir() + "/memory/episodes";
    QDir().mkpath(dir);

    QFile out(dir + "/" + id + ".json");
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        std::fprintf(stderr, "Cannot write episode: %s\n", (dir + "/" + id + ".json").toUtf8().constData());
        return false;
    }
    out.write(QJsonDocument(ep).toJson(QJsonDocument::Indented));
    out.close();

    QFile idx(dir + "/index.jsonl");
    if (idx.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Append)) {
        QJsonObject line;
        line.insert(QStringLiteral("id"), id);
        line.insert(QStringLiteral("date"), ep.value(QStringLiteral("date")));
        line.insert(QStringLiteral("topics"), ep.value(QStringLiteral("topics")));
        line.insert(QStringLiteral("summary"), summary);
        line.insert(QStringLiteral("weak_points"), ep.value(QStringLiteral("weak_points")));
        line.insert(QStringLiteral("stats"), stats);
        idx.write(QJsonDocument(line).toJson(QJsonDocument::Compact));
        idx.write("\n");
        idx.close();
    }

    std::printf("Episode: %s\n", (dir + "/" + id + ".json").toUtf8().constData());
    return true;
}
