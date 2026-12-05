#include <QApplication>
#include <QFont>
#include <QStringList>
#include <QWebSocket>
#include <QUrl>
#include <QUrlQuery>
#include <QEventLoop>
#include <QTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>
#include <QElapsedTimer>

#include <cstdio>

#include "config.h"
#include "mainwindow.h"
#include "aliyunasr.h"
#include "aiclient.h"
#include "evalrunner.h"
#include "episodearchiver.h"
#include "loopbackaudio.h"
#include "memorystore.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("MeetingAI"));
    app.setApplicationDisplayName(QStringLiteral("会议 AI 助手"));

    QFont font(QStringLiteral("Microsoft YaHei UI"));
    font.setPointSize(10);
    app.setFont(font);

    const Config cfg = Config::load();

    const QStringList args = QApplication::arguments();
    if (args.contains(QStringLiteral("--test-token"))) {
        QString err;
        const QString token = AliyunToken::fetch(cfg.aliyunAkId, cfg.aliyunAkSecret,
                                                 cfg.aliyunRegion, &err);
        if (token.isEmpty()) {
            std::fprintf(stderr, "TOKEN FAIL: %s\n", err.toUtf8().constData());
            return 1;
        }
        std::printf("TOKEN OK: length=%d\n", token.size());
        return 0;
    }

    if (args.contains(QStringLiteral("--test-asr"))) {
        QString err;
        const QString token = AliyunToken::fetch(cfg.aliyunAkId, cfg.aliyunAkSecret,
                                                 cfg.aliyunRegion, &err);
        if (token.isEmpty()) {
            std::fprintf(stderr, "TOKEN FAIL: %s\n", err.toUtf8().constData());
            return 1;
        }

        QWebSocket ws;
        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        bool started = false;

        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(&ws, &QWebSocket::connected, &loop, [&]() {
            const QJsonObject header{
                {QStringLiteral("appkey"), cfg.aliyunAppKey},
                {QStringLiteral("message_id"),
                 QUuid::createUuid().toString(QUuid::Id128)},
                {QStringLiteral("task_id"),
                 QUuid::createUuid().toString(QUuid::Id128)},
                {QStringLiteral("namespace"), QStringLiteral("SpeechTranscriber")},
                {QStringLiteral("name"), QStringLiteral("StartTranscription")}};
            const QJsonObject payload{{QStringLiteral("format"), QStringLiteral("pcm")},
                                      {QStringLiteral("sample_rate"), 16000}};
            const QJsonObject root{{QStringLiteral("header"), header},
                                   {QStringLiteral("payload"), payload}};
            ws.sendTextMessage(QString::fromUtf8(
                QJsonDocument(root).toJson(QJsonDocument::Compact)));
        });
        QObject::connect(&ws, &QWebSocket::textMessageReceived, &loop,
                         [&](const QString &message) {
            const QJsonObject obj = QJsonDocument::fromJson(message.toUtf8()).object();
            const QString name = obj.value(QStringLiteral("header")).toObject()
                                     .value(QStringLiteral("name")).toString();
            if (name == QStringLiteral("TranscriptionStarted")) {
                started = true;
                loop.quit();
            } else if (name == QStringLiteral("TaskFailed")) {
                std::fprintf(stderr, "ASR FAIL: %s\n", message.toUtf8().constData());
                loop.quit();
            }
        });
        QObject::connect(&ws, &QWebSocket::errorOccurred, &loop,
                         [&](QAbstractSocket::SocketError) {
            std::fprintf(stderr, "WS ERROR: %s\n", ws.errorString().toUtf8().constData());
            loop.quit();
        });

        QUrl url(cfg.aliyunWsUrl);
        QUrlQuery q;
        q.addQueryItem(QStringLiteral("token"), token);
        url.setQuery(q);
        ws.open(url);
        timer.start(10000);
        loop.exec();

        if (started) {
            std::printf("ASR OK: AppKey 与实时服务可用\n");
            return 0;
        }
        return 1;
    }

    if (args.contains(QStringLiteral("--dashboard"))) {
        return EvalRunner::generateDashboard() == 0 ? 0 : 1;
    }

    if (args.contains(QStringLiteral("--eval"))) {
        QString path;
        const int idx = args.indexOf(QStringLiteral("--eval"));
        if (idx >= 0 && idx + 1 < args.size()
            && !args.at(idx + 1).startsWith(QStringLiteral("--")))
            path = args.at(idx + 1);
        EvalRunner runner(cfg);
        return runner.run(path) > 0 ? 0 : 1;
    }

    if (args.contains(QStringLiteral("--judge"))) {
        QString path;
        const int idx = args.indexOf(QStringLiteral("--judge"));
        if (idx >= 0 && idx + 1 < args.size()
            && !args.at(idx + 1).startsWith(QStringLiteral("--")))
            path = args.at(idx + 1);
        EvalRunner runner(cfg);
        return runner.judge(path) > 0 ? 0 : 1;
    }

    if (args.contains(QStringLiteral("--pairwise"))) {
        QString a;
        QString b;
        const int idx = args.indexOf(QStringLiteral("--pairwise"));
        if (idx >= 0 && idx + 1 < args.size()
            && !args.at(idx + 1).startsWith(QStringLiteral("--")))
            a = args.at(idx + 1);
        if (idx >= 0 && idx + 2 < args.size()
            && !args.at(idx + 2).startsWith(QStringLiteral("--")))
            b = args.at(idx + 2);
        EvalRunner runner(cfg);
        return runner.pairwise(a, b) > 0 ? 0 : 1;
    }

    if (args.contains(QStringLiteral("--report"))) {
        QString path;
        const int idx = args.indexOf(QStringLiteral("--report"));
        if (idx >= 0 && idx + 1 < args.size()
            && !args.at(idx + 1).startsWith(QStringLiteral("--")))
            path = args.at(idx + 1);
        EvalRunner runner(cfg);
        return runner.report(path) > 0 ? 0 : 1;
    }

    if (args.contains(QStringLiteral("--archive-session"))) {
        const int idx = args.indexOf(QStringLiteral("--archive-session"));
        QString path;
        if (idx >= 0 && idx + 1 < args.size())
            path = args.at(idx + 1);
        if (path.isEmpty()) {
            std::fprintf(stderr, "usage: MeetingAI.exe --archive-session <session.jsonl>\n");
            return 1;
        }
        EpisodeArchiver archiver(cfg);
        return archiver.archive(path) ? 0 : 1;
    }

    if (args.contains(QStringLiteral("--list-audio"))) {
        const QStringList devs = LoopbackAudio::listRenderDevices();
        std::printf("Render devices:\n");
        for (const QString &d : devs)
            std::printf(" - %s\n", d.toUtf8().constData());
        return 0;
    }

    if (args.contains(QStringLiteral("--test-loopback"))) {
        LoopbackAudio lb;
        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        qint64 bytes = 0;
        QObject::connect(&lb, &LoopbackAudio::pcmReady, &loop,
                         [&](const QByteArray &p) { bytes += p.size(); });
        QObject::connect(&lb, &LoopbackAudio::errorOccurred, &loop,
                         [&](const QString &e) {
            std::fprintf(stderr, "LOOPBACK ERROR: %s\n", e.toUtf8().constData());
            loop.quit();
        });
        if (!lb.start()) {
            std::fprintf(stderr, "LOOPBACK START FAILED\n");
            return 1;
        }
        timer.start(2000);
        loop.exec();
        lb.stop();
        std::printf("LOOPBACK OK bytes=%lld\n", static_cast<long long>(bytes));
        return 0;
    }

    if (args.contains(QStringLiteral("--ask"))) {
        const int idx = args.indexOf(QStringLiteral("--ask"));
        QString question;
        if (idx >= 0 && idx + 1 < args.size())
            question = args.at(idx + 1);
        if (question.trimmed().isEmpty()) {
            std::fprintf(stderr, "usage: MeetingAI.exe --ask \"question\"\n");
            return 1;
        }

        AIClient ai(cfg.aiBaseUrl, cfg.aiApiKey, cfg.aiModel,
                    cfg.systemPrompt, cfg.historyTokenBudget);
        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);

        bool finished = false;
        QString reply;
        QString err;
        QObject::connect(&ai, &AIClient::answered, &loop, [&](const QString &r) {
            reply = r;
            finished = true;
            loop.quit();
        });
        QObject::connect(&ai, &AIClient::failed, &loop, [&](const QString &e) {
            err = e;
            finished = true;
            loop.quit();
        });

        QElapsedTimer elapsed;
        elapsed.start();
        ai.ask(question);
        if (!finished) {
            timer.start(60000);
            loop.exec();
        }
        if (!finished)
            err = QStringLiteral("timeout");

        const QJsonObject usage = ai.lastUsage();
        std::printf("latency: %lld ms\n", static_cast<long long>(elapsed.elapsed()));
        std::printf("prompt_tokens: %d  completion_tokens: %d  cache_hit: %d\n",
                    usage.value(QStringLiteral("prompt_tokens")).toInt(),
                    usage.value(QStringLiteral("completion_tokens")).toInt(),
                    usage.value(QStringLiteral("prompt_cache_hit_tokens")).toInt());
        if (!err.isEmpty()) {
            std::fprintf(stderr, "ERROR: %s\n", err.toUtf8().constData());
            return 1;
        }
        std::printf("%s\n", reply.toUtf8().constData());
        return 0;
    }

    if (args.contains(QStringLiteral("--suggest-keywords"))) {
        MemoryStore store;
        store.load();
        const QJsonObject all = store.keywordSuggestions();
        for (auto it = all.constBegin(); it != all.constEnd(); ++it) {
            const QJsonObject item = it.value().toObject();
            QStringList existing;
            for (const QJsonValue &v : item.value(QStringLiteral("existing")).toArray())
                existing << v.toString();
            QStringList suggested;
            for (const QJsonValue &v : item.value(QStringLiteral("suggested")).toArray())
                suggested << v.toString();
            std::printf("%s\n", it.key().toUtf8().constData());
            std::printf("  existing: %s\n", existing.join(QStringLiteral(", ")).toUtf8().constData());
            std::printf("  suggested: %s\n\n", suggested.join(QStringLiteral(", ")).toUtf8().constData());
        }
        return 0;
    }

    if (args.contains(QStringLiteral("--memory-context"))) {
        const int idx = args.indexOf(QStringLiteral("--memory-context"));
        const QString question = idx >= 0 ? args.value(idx + 1) : QString();
        if (question.trimmed().isEmpty()) {
            std::fprintf(stderr, "usage: MeetingAI-cli.exe --memory-context \"question\"\n");
            return 1;
        }
        MemoryStore store;
        store.load();
        const QString ctx = store.contextForQuestion(question);
        std::printf("%s\n", ctx.isEmpty() ? "(empty)" : ctx.toUtf8().constData());
        return 0;
    }

    MainWindow w(cfg);
    w.show();

    return app.exec();
}
