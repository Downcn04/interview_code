#include "evalrunner.h"

#include "aiclient.h"
#include "memorystore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QMap>
#include <QStringList>
#include <QVector>
#include <QRegularExpression>
#include <QCryptographicHash>

#include <cstdio>

EvalRunner::EvalRunner(const Config &cfg)
    : m_cfg(cfg)
{
}

QString EvalRunner::projectRoot()
{
    const QStringList dirs = {
        QDir::currentPath(),
        QCoreApplication::applicationDirPath(),
        QCoreApplication::applicationDirPath() + "/..",
        QCoreApplication::applicationDirPath() + "/../..",
    };
    for (const QString &d : dirs) {
        const QString clean = QDir::cleanPath(d);
        if (QFileInfo::exists(clean + "/eval/questions.jsonl"))
            return clean;
    }
    return QDir::cleanPath(QCoreApplication::applicationDirPath() + "/..");
}

int EvalRunner::run(const QString &questionsPath)
{
    const QString root = projectRoot();
    const QString qPath = questionsPath.isEmpty() ? root + "/eval/questions.jsonl"
                                                  : questionsPath;

    QFile qf(qPath);
    if (!qf.open(QIODevice::ReadOnly | QIODevice::Text)) {
        std::fprintf(stderr, "Cannot open questions: %s\n", qPath.toUtf8().constData());
        return 0;
    }

    QVector<QJsonObject> questions;
    while (!qf.atEnd()) {
        const QByteArray line = qf.readLine().trimmed();
        if (line.isEmpty())
            continue;
        const QJsonObject o = QJsonDocument::fromJson(line).object();
        const bool hasTurns = o.value(QStringLiteral("turns")).isArray()
                              && !o.value(QStringLiteral("turns")).toArray().isEmpty();
        const bool hasQuestion = !o.value(QStringLiteral("question")).toString().trimmed().isEmpty();
        if (!hasTurns && !hasQuestion)
            continue;
        questions.append(o);
    }
    qf.close();

    if (questions.isEmpty()) {
        std::fprintf(stderr, "No questions found.\n");
        return 0;
    }

    QDir().mkpath(root + "/eval/results");
    const QString runId = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    const QString outPath = root + "/eval/results/" + runId + ".jsonl";
    const QString promptHash = QString::fromLatin1(
        QCryptographicHash::hash(m_cfg.systemPrompt.toUtf8(), QCryptographicHash::Sha1)
            .toHex().left(8));

    QFile out(outPath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        std::fprintf(stderr, "Cannot write results: %s\n", outPath.toUtf8().constData());
        return 0;
    }

    std::printf("Run %s (prompt %s): %d questions\n", runId.toUtf8().constData(),
                promptHash.toUtf8().constData(), questions.size());

    int done = 0;
    for (int i = 0; i < questions.size(); ++i) {
        const QJsonObject q = questions.at(i);

        QJsonArray turns = q.value(QStringLiteral("turns")).toArray();
        const bool multi = !turns.isEmpty();
        if (!multi) {
            QJsonObject t;
            t.insert(QStringLiteral("q"), q.value(QStringLiteral("question")));
            if (q.contains(QStringLiteral("expected_points")))
                t.insert(QStringLiteral("expected_points"),
                         q.value(QStringLiteral("expected_points")));
            turns.append(t);
        }

        AIClient ai(m_cfg.aiBaseUrl, m_cfg.aiApiKey, m_cfg.aiModel,
                    m_cfg.systemPrompt, m_cfg.historyTokenBudget);

        QJsonArray context;
        for (int ti = 0; ti < turns.size(); ++ti) {
            const QJsonObject turnObj = turns.at(ti).toObject();
            const QString text = turnObj.value(QStringLiteral("q")).toString();
            const QJsonArray expected = turnObj.value(QStringLiteral("expected_points")).toArray();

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
            ai.ask(text);
            if (!finished) {
                timer.start(60000);
                loop.exec();
            }
            const qint64 latencyMs = elapsed.elapsed();
            if (!finished)
                err = QStringLiteral("timeout");

            QJsonObject rec;
            rec.insert(QStringLiteral("run"), runId);
            rec.insert(QStringLiteral("ts"), QDateTime::currentDateTime().toString(Qt::ISODate));
            rec.insert(QStringLiteral("model"), m_cfg.aiModel);
            rec.insert(QStringLiteral("prompt_hash"), promptHash);
            rec.insert(QStringLiteral("id"), q.contains(QStringLiteral("id"))
                                                ? q.value(QStringLiteral("id"))
                                                : QJsonValue(i + 1));
            rec.insert(QStringLiteral("tag"), q.value(QStringLiteral("tag")));
            if (q.contains(QStringLiteral("title")))
                rec.insert(QStringLiteral("title"), q.value(QStringLiteral("title")));
            if (multi) {
                rec.insert(QStringLiteral("turn"), ti + 1);
                if (!context.isEmpty())
                    rec.insert(QStringLiteral("context"), context);
            }
            rec.insert(QStringLiteral("question"), text);
            rec.insert(QStringLiteral("answer"), reply);
            rec.insert(QStringLiteral("error"), err);
            rec.insert(QStringLiteral("latencyMs"), static_cast<double>(latencyMs));
            rec.insert(QStringLiteral("usage"), ai.lastUsage());
            if (!expected.isEmpty())
                rec.insert(QStringLiteral("expected_points"), expected);

            out.write(QJsonDocument(rec).toJson(QJsonDocument::Compact));
            out.write("\n");
            out.flush();
            ++done;

            if (multi && !reply.trimmed().isEmpty()) {
                QJsonObject c;
                c.insert(QStringLiteral("q"), text);
                c.insert(QStringLiteral("a"), reply);
                context.append(c);
            }

            const QString turnTag = multi
                ? QStringLiteral(" t%1/%2").arg(ti + 1).arg(turns.size())
                : QStringLiteral("");
            std::printf("[%d/%d]%s %lld ms  %s\n", i + 1, questions.size(),
                        turnTag.toUtf8().constData(), static_cast<long long>(latencyMs),
                        err.isEmpty() ? "ok" : err.toUtf8().constData());
        }
    }

    out.close();
    std::printf("Results: %s\n", outPath.toUtf8().constData());

    generateDashboard();
    return done;
}

static QString extractJsonObject(const QString &text)
{
    const int start = text.indexOf(QLatin1Char('{'));
    if (start < 0)
        return QString();

    int depth = 0;
    bool inStr = false;
    bool esc = false;
    for (int i = start; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (inStr) {
            if (esc)
                esc = false;
            else if (c == QLatin1Char('\\'))
                esc = true;
            else if (c == QLatin1Char('"'))
                inStr = false;
        } else {
            if (c == QLatin1Char('"'))
                inStr = true;
            else if (c == QLatin1Char('{'))
                ++depth;
            else if (c == QLatin1Char('}')) {
                --depth;
                if (depth == 0)
                    return text.mid(start, i - start + 1);
            }
        }
    }
    return QString();
}

static QString resultIdKey(const QJsonObject &o);
static QMap<QString, QJsonObject> loadResultFile(const QString &path, QString *error);

int EvalRunner::judge(const QString &resultsPath)
{
    const QString root = projectRoot();

    QString path = resultsPath;
    if (path.isEmpty()) {
        const QDir dir(root + "/eval/results");
        const QStringList files = dir.entryList({QStringLiteral("*.jsonl")},
                                                QDir::Files, QDir::Name);
        QStringList base;
        for (const QString &f : files) {
            if (f.endsWith(QStringLiteral(".judged.jsonl"))
                || f.startsWith(QStringLiteral("pairwise-")))
                continue;
            base.append(f);
        }
        if (base.isEmpty()) {
            std::fprintf(stderr, "No results to judge.\n");
            return 0;
        }
        path = dir.filePath(base.last());
    }

    const QString promptPath = root + "/eval/judge_prompt.txt";
    QFile pf(promptPath);
    if (!pf.open(QIODevice::ReadOnly | QIODevice::Text)) {
        std::fprintf(stderr, "Cannot open judge prompt: %s\n", promptPath.toUtf8().constData());
        return 0;
    }
    const QString judgePrompt = QString::fromUtf8(pf.readAll()).trimmed();
    pf.close();
    if (judgePrompt.isEmpty()) {
        std::fprintf(stderr, "Judge prompt is empty.\n");
        return 0;
    }

    QFile in(path);
    if (!in.open(QIODevice::ReadOnly | QIODevice::Text)) {
        std::fprintf(stderr, "Cannot open results: %s\n", path.toUtf8().constData());
        return 0;
    }
    QVector<QJsonObject> items;
    while (!in.atEnd()) {
        const QByteArray line = in.readLine().trimmed();
        if (line.isEmpty())
            continue;
        items.append(QJsonDocument::fromJson(line).object());
    }
    in.close();

    const QMap<QString, QJsonObject> qMap = loadResultFile(root + "/eval/questions.jsonl", nullptr);

    QString outPath = path;
    if (outPath.endsWith(QStringLiteral(".jsonl")))
        outPath.chop(6);
    outPath += QStringLiteral(".judged.jsonl");

    QFile out(outPath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        std::fprintf(stderr, "Cannot write judged results: %s\n", outPath.toUtf8().constData());
        return 0;
    }

    static const char *const keys[5] = {"relevance", "factuality", "spoken_style",
                                        "length", "followup"};
    static const double weights[5] = {0.30, 0.35, 0.15, 0.10, 0.10};

    std::printf("Judge %s: %d items\n", path.toUtf8().constData(), items.size());
    int judged = 0;

    for (int i = 0; i < items.size(); ++i) {
        const QJsonObject it = items.at(i);
        const QString question = it.value(QStringLiteral("question")).toString();
        const QString answer = it.value(QStringLiteral("answer")).toString();
        const QString itemErr = it.value(QStringLiteral("error")).toString();

        QJsonObject rec;
        rec.insert(QStringLiteral("run"), it.value(QStringLiteral("run")));
        rec.insert(QStringLiteral("id"), it.value(QStringLiteral("id")));
        if (it.contains(QStringLiteral("turn")))
            rec.insert(QStringLiteral("turn"), it.value(QStringLiteral("turn")));
        if (it.contains(QStringLiteral("title")))
            rec.insert(QStringLiteral("title"), it.value(QStringLiteral("title")));

        if (!itemErr.isEmpty() || answer.trimmed().isEmpty()) {
            rec.insert(QStringLiteral("judge_error"),
                       QStringLiteral("answer empty or item error"));
            out.write(QJsonDocument(rec).toJson(QJsonDocument::Compact));
            out.write("\n");
            std::printf("[%d/%d] skip (no answer)\n", i + 1, items.size());
            continue;
        }

        QString userContent;
        const QJsonArray ctx = it.value(QStringLiteral("context")).toArray();
        if (!ctx.isEmpty()) {
            userContent += QStringLiteral("【前几轮对话】\n");
            for (const QJsonValue &cv : ctx) {
                const QJsonObject co = cv.toObject();
                userContent += QStringLiteral("问：") + co.value(QStringLiteral("q")).toString()
                             + QStringLiteral("\n答：") + co.value(QStringLiteral("a")).toString()
                             + QStringLiteral("\n\n");
            }
            userContent += QStringLiteral("【本轮问题】\n") + question;
        } else {
            userContent = QStringLiteral("【面试问题】\n") + question;
        }
        if (it.contains(QStringLiteral("tag")))
            userContent += QStringLiteral("\n\n【标签】") + it.value(QStringLiteral("tag")).toString();
        userContent += QStringLiteral("\n\n【候选回答】\n") + answer;

        QJsonArray expected = it.value(QStringLiteral("expected_points")).toArray();
        if (expected.isEmpty()) {
            const QJsonObject qObj = qMap.value(resultIdKey(it));
            expected = qObj.value(QStringLiteral("expected_points")).toArray();
        }
        if (!expected.isEmpty()) {
            userContent += QStringLiteral("\n\n【期望要点】\n");
            for (int k = 0; k < expected.size(); ++k) {
                userContent += QString::number(k + 1) + QStringLiteral(". ")
                             + expected.at(k).toString() + QStringLiteral("\n");
            }
            userContent += QStringLiteral(
                "\n请逐条判断候选回答是否覆盖这些要点，并在 JSON 中输出 covered_points（true/false 数组）和 missing_points。");
        }

        QJsonObject judgeObj;
        QString judgeErr;
        QString lastRaw;
        for (int attempt = 0; attempt < 2 && judgeObj.isEmpty(); ++attempt) {
            AIClient ai(m_cfg.judgeBaseUrl, m_cfg.judgeApiKey, m_cfg.judgeModel,
                        judgePrompt, 0);
            ai.setTemperature(0.0);
            ai.setJsonMode(true);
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

            ai.ask(userContent);
            if (!finished) {
                timer.start(60000);
                loop.exec();
            }
            if (!finished)
                err = QStringLiteral("timeout");
            if (!err.isEmpty()) {
                judgeErr = err;
                continue;
            }

            lastRaw = reply;
            const QString json = extractJsonObject(reply);
            if (json.isEmpty()) {
                judgeErr = QStringLiteral("no json");
                continue;
            }
            QJsonParseError pe;
            const QJsonDocument jd = QJsonDocument::fromJson(json.toUtf8(), &pe);
            if (pe.error != QJsonParseError::NoError || !jd.isObject()) {
                judgeErr = QStringLiteral("invalid json");
                continue;
            }
            judgeObj = jd.object();
        }

        if (judgeObj.isEmpty()) {
            rec.insert(QStringLiteral("judge_error"),
                       judgeErr.isEmpty() ? QStringLiteral("unknown") : judgeErr);
            if (!lastRaw.isEmpty())
                rec.insert(QStringLiteral("judge_raw"), lastRaw.left(800));
            out.write(QJsonDocument(rec).toJson(QJsonDocument::Compact));
            out.write("\n");
            std::printf("[%d/%d] judge error: %s\n", i + 1, items.size(),
                        judgeErr.toUtf8().constData());
            continue;
        }

        QJsonObject scores;
        double sum = 0.0;
        double wsum = 0.0;
        for (int k = 0; k < 5; ++k) {
            const QString key = QString::fromLatin1(keys[k]);
            QJsonObject dim = judgeObj.value(key).toObject();
            const QJsonValue sv = dim.value(QStringLiteral("score"));
            if (!sv.isDouble()) {
                scores.insert(key, QJsonValue());
                continue;
            }
            int s = sv.toInt();
            if (s < 1)
                s = 1;
            if (s > 5)
                s = 5;
            dim.insert(QStringLiteral("score"), s);
            scores.insert(key, dim);
            sum += s * weights[k];
            wsum += weights[k];
        }

        const double overall = wsum > 0.0 ? sum / wsum : 0.0;
        const int fact = scores.value(QStringLiteral("factuality")).toObject()
                             .value(QStringLiteral("score")).toInt();
        const bool pass = (overall >= 3.5 && fact >= 3);

        rec.insert(QStringLiteral("judge_model"), m_cfg.judgeModel);
        rec.insert(QStringLiteral("judged_at"),
                   QDateTime::currentDateTime().toString(Qt::ISODate));
        rec.insert(QStringLiteral("scores"), scores);
        rec.insert(QStringLiteral("overall"), overall);
        rec.insert(QStringLiteral("pass"), pass);
        rec.insert(QStringLiteral("summary"),
                   judgeObj.value(QStringLiteral("summary")).toString());
        if (judgeObj.value(QStringLiteral("weaknesses")).isArray())
            rec.insert(QStringLiteral("weaknesses"),
                       judgeObj.value(QStringLiteral("weaknesses")));
        if (!expected.isEmpty()) {
            rec.insert(QStringLiteral("expected_points"), expected);
            if (judgeObj.value(QStringLiteral("covered_points")).isArray())
                rec.insert(QStringLiteral("covered_points"),
                           judgeObj.value(QStringLiteral("covered_points")));
            if (judgeObj.value(QStringLiteral("missing_points")).isArray())
                rec.insert(QStringLiteral("missing_points"),
                           judgeObj.value(QStringLiteral("missing_points")));
        }

        out.write(QJsonDocument(rec).toJson(QJsonDocument::Compact));
        out.write("\n");
        out.flush();
        ++judged;

        std::printf("[%d/%d] overall=%.2f %s\n", i + 1, items.size(), overall,
                    pass ? "pass" : "fail");
    }

    out.close();
    std::printf("Judged: %s (%d)\n", outPath.toUtf8().constData(), judged);

    generateDashboard();
    return judged;
}

static QString resultIdKey(const QJsonObject &o)
{
    QString key;
    const QJsonValue v = o.value(QStringLiteral("id"));
    if (v.isDouble())
        key = QString::number(v.toInt());
    else if (v.isString())
        key = v.toString();
    else
        key = o.value(QStringLiteral("question")).toString();
    if (o.contains(QStringLiteral("turn")))
        key += QStringLiteral(":") + QString::number(o.value(QStringLiteral("turn")).toInt());
    return key;
}

static QMap<QString, QJsonObject> loadResultFile(const QString &path, QString *error)
{
    QMap<QString, QJsonObject> out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (error)
            *error = QStringLiteral("cannot open ") + path;
        return out;
    }
    while (!f.atEnd()) {
        const QByteArray line = f.readLine().trimmed();
        if (line.isEmpty())
            continue;
        const QJsonObject o = QJsonDocument::fromJson(line).object();
        if (o.isEmpty())
            continue;
        out.insert(resultIdKey(o), o);
    }
    return out;
}

static QString safeFileStem(const QString &path)
{
    QString s = QFileInfo(path).completeBaseName();
    s.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]")), QStringLiteral("_"));
    return s;
}

int EvalRunner::pairwise(const QString &fileA, const QString &fileB)
{
    const QString root = projectRoot();
    const QDir resultsDir(root + "/eval/results");

    QString a = fileA;
    QString b = fileB;
    if (a.isEmpty() || b.isEmpty()) {
        const QStringList files = resultsDir.entryList({QStringLiteral("*.jsonl")},
                                                       QDir::Files, QDir::Name);
        QStringList base;
        for (const QString &f : files) {
            if (f.endsWith(QStringLiteral(".judged.jsonl"))
                || f.startsWith(QStringLiteral("pairwise-")))
                continue;
            base.append(f);
        }
        if (base.size() < 2) {
            std::fprintf(stderr, "Need at least 2 result files for pairwise.\n");
            return 0;
        }
        a = resultsDir.filePath(base.at(base.size() - 2));
        b = resultsDir.filePath(base.at(base.size() - 1));
    }

    QString err;
    const QMap<QString, QJsonObject> mapA = loadResultFile(a, &err);
    if (mapA.isEmpty()) {
        std::fprintf(stderr, "%s\n", err.toUtf8().constData());
        return 0;
    }
    const QMap<QString, QJsonObject> mapB = loadResultFile(b, &err);
    if (mapB.isEmpty()) {
        std::fprintf(stderr, "%s\n", err.toUtf8().constData());
        return 0;
    }

    const QString promptPath = root + "/eval/pairwise_prompt.txt";
    QFile pf(promptPath);
    if (!pf.open(QIODevice::ReadOnly | QIODevice::Text)) {
        std::fprintf(stderr, "Cannot open pairwise prompt: %s\n", promptPath.toUtf8().constData());
        return 0;
    }
    const QString pairPrompt = QString::fromUtf8(pf.readAll()).trimmed();
    pf.close();
    if (pairPrompt.isEmpty()) {
        std::fprintf(stderr, "Pairwise prompt is empty.\n");
        return 0;
    }

    const QString outPath = root + "/eval/results/pairwise-" + safeFileStem(a)
                            + "__vs__" + safeFileStem(b) + ".jsonl";
    QFile out(outPath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        std::fprintf(stderr, "Cannot write pairwise results: %s\n", outPath.toUtf8().constData());
        return 0;
    }

    std::printf("Pairwise A=%s  B=%s\n", QFileInfo(a).fileName().toUtf8().constData(),
                QFileInfo(b).fileName().toUtf8().constData());

    auto askPair = [&](const QString &user, QString *winner, QString *reason,
                       QString *callErr) -> bool {
        AIClient ai(m_cfg.judgeBaseUrl, m_cfg.judgeApiKey, m_cfg.judgeModel,
                    pairPrompt, 0);
        ai.setTemperature(0.0);
        ai.setJsonMode(true);
        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);

        bool finished = false;
        QString reply;
        QString err2;
        QObject::connect(&ai, &AIClient::answered, &loop, [&](const QString &r) {
            reply = r;
            finished = true;
            loop.quit();
        });
        QObject::connect(&ai, &AIClient::failed, &loop, [&](const QString &e) {
            err2 = e;
            finished = true;
            loop.quit();
        });

        ai.ask(user);
        if (!finished) {
            timer.start(60000);
            loop.exec();
        }
        if (!finished)
            err2 = QStringLiteral("timeout");
        if (!err2.isEmpty()) {
            *callErr = err2;
            return false;
        }
        const QString json = extractJsonObject(reply);
        if (json.isEmpty()) {
            *callErr = QStringLiteral("no json");
            return false;
        }
        const QJsonObject o = QJsonDocument::fromJson(json.toUtf8()).object();
        if (o.isEmpty()) {
            *callErr = QStringLiteral("invalid json");
            return false;
        }
        *winner = o.value(QStringLiteral("winner")).toString().trimmed();
        *reason = o.value(QStringLiteral("reason")).toString();
        return true;
    };

    int compared = 0, aWins = 0, bWins = 0, ties = 0, skipped = 0, errors = 0;

    for (auto it = mapA.constBegin(); it != mapA.constEnd(); ++it) {
        if (!mapB.contains(it.key()))
            continue;
        const QJsonObject oa = it.value();
        const QJsonObject ob = mapB.value(it.key());
        const QString question = oa.value(QStringLiteral("question")).toString();
        const QString ansA = oa.value(QStringLiteral("answer")).toString();
        const QString ansB = ob.value(QStringLiteral("answer")).toString();
        if (ansA.trimmed().isEmpty() || ansB.trimmed().isEmpty()) {
            ++skipped;
            continue;
        }

        auto userFor = [&](bool swapped) {
            return QStringLiteral("【面试问题】\n") + question
                 + QStringLiteral("\n\n【回答一】\n") + (swapped ? ansB : ansA)
                 + QStringLiteral("\n\n【回答二】\n") + (swapped ? ansA : ansB);
        };

        QString w1, r1, e1;
        QString w2, r2, e2;
        const bool ok1 = askPair(userFor(false), &w1, &r1, &e1);
        const bool ok2 = askPair(userFor(true), &w2, &r2, &e2);

        auto normalize = [](const QString &w, bool swapped) -> QString {
            if (w == QStringLiteral("一")
                || w.compare(QStringLiteral("A"), Qt::CaseInsensitive) == 0)
                return swapped ? QStringLiteral("B") : QStringLiteral("A");
            if (w == QStringLiteral("二")
                || w.compare(QStringLiteral("B"), Qt::CaseInsensitive) == 0)
                return swapped ? QStringLiteral("A") : QStringLiteral("B");
            return QStringLiteral("tie");
        };

        QString finalWinner;
        QString reason;
        if (ok1 && ok2) {
            const QString n1 = normalize(w1, false);
            const QString n2 = normalize(w2, true);
            if (n1 == n2) {
                finalWinner = n1;
                reason = r1;
            } else {
                finalWinner = QStringLiteral("tie");
                reason = QStringLiteral("两轮顺序结果不一致(%1/%2)").arg(n1, n2);
            }
        } else if (ok1) {
            finalWinner = normalize(w1, false);
            reason = r1;
        } else if (ok2) {
            finalWinner = normalize(w2, true);
            reason = r2;
        } else {
            finalWinner = QStringLiteral("error");
            reason = e1 + QStringLiteral(" | ") + e2;
        }

        if (finalWinner == QStringLiteral("A"))
            ++aWins;
        else if (finalWinner == QStringLiteral("B"))
            ++bWins;
        else if (finalWinner == QStringLiteral("tie"))
            ++ties;
        else
            ++errors;
        ++compared;

        QJsonObject rec;
        rec.insert(QStringLiteral("id"), oa.value(QStringLiteral("id")));
        rec.insert(QStringLiteral("question"), question);
        rec.insert(QStringLiteral("winner"), finalWinner);
        rec.insert(QStringLiteral("reason"), reason);
        rec.insert(QStringLiteral("round1"), w1);
        rec.insert(QStringLiteral("round2"), w2);
        out.write(QJsonDocument(rec).toJson(QJsonDocument::Compact));
        out.write("\n");
        out.flush();

        std::printf("[%d] %s  %s\n", compared, finalWinner.toUtf8().constData(),
                    question.left(16).toUtf8().constData());
    }

    out.close();
    std::printf("Compared=%d  A wins=%d  B wins=%d  tie=%d  error=%d  skip=%d\n",
                compared, aWins, bWins, ties, errors, skipped);
    std::printf("Pairwise result: %s\n", outPath.toUtf8().constData());
    return compared;
}

int EvalRunner::report(const QString &judgedPath)
{
    const QString root = projectRoot();
    const QDir resultsDir(root + "/eval/results");

    QString path = judgedPath;
    if (path.isEmpty()) {
        const QStringList files = resultsDir.entryList({QStringLiteral("*.judged.jsonl")},
                                                       QDir::Files, QDir::Name);
        if (files.isEmpty()) {
            std::fprintf(stderr, "No judged results to report.\n");
            return 0;
        }
        path = resultsDir.filePath(files.last());
    }

    QString basePath = path;
    if (basePath.endsWith(QStringLiteral(".judged.jsonl")))
        basePath.chop(13);
    basePath += QStringLiteral(".jsonl");

    QFile jf(path);
    if (!jf.open(QIODevice::ReadOnly | QIODevice::Text)) {
        std::fprintf(stderr, "Cannot open judged results: %s\n", path.toUtf8().constData());
        return 0;
    }
    QVector<QJsonObject> judged;
    while (!jf.atEnd()) {
        const QByteArray line = jf.readLine().trimmed();
        if (line.isEmpty())
            continue;
        judged.append(QJsonDocument::fromJson(line).object());
    }
    jf.close();
    if (judged.isEmpty()) {
        std::fprintf(stderr, "Judged results empty.\n");
        return 0;
    }

    const QMap<QString, QJsonObject> answers = loadResultFile(basePath, nullptr);
    const QString runId = judged.first().value(QStringLiteral("run")).toString(
        QFileInfo(path).completeBaseName());

    int passN = 0;
    int ovN = 0;
    double ovSum = 0.0;
    for (const QJsonObject &j : judged) {
        if (j.value(QStringLiteral("pass")).toBool())
            ++passN;
        if (j.value(QStringLiteral("overall")).isDouble()) {
            ovSum += j.value(QStringLiteral("overall")).toDouble();
            ++ovN;
        }
    }
    const double avg = ovN ? ovSum / ovN : 0.0;

    QString md;
    md += QStringLiteral("# Eval 失败 Case 报告\n\n");
    md += QStringLiteral("- run: %1\n").arg(runId);
    md += QStringLiteral("- 生成时间: %1\n").arg(QDateTime::currentDateTime().toString(Qt::ISODate));
    md += QStringLiteral("- 题目数: %1\n").arg(judged.size());
    md += QStringLiteral("- 通过: %1/%2\n").arg(passN).arg(judged.size());
    md += QStringLiteral("- 平均综合: %1\n\n").arg(QString::number(avg, 'f', 2));

    const char *const keys[5] = {"relevance", "factuality", "spoken_style", "length", "followup"};
    const char *const labels[5] = {"相关", "事实", "口语", "密度", "追问"};
    int failN = 0;

    for (const QJsonObject &j : judged) {
        const double ov = j.value(QStringLiteral("overall")).toDouble();
        const bool pass = j.value(QStringLiteral("pass")).toBool();
        if (pass && ov >= 3.5)
            continue;
        ++failN;

        const QString id = resultIdKey(j);
        const QJsonObject ansObj = answers.value(id);
        QString question = j.value(QStringLiteral("question")).toString();
        if (question.isEmpty())
            question = ansObj.value(QStringLiteral("question")).toString();
        const QString answer = ansObj.value(QStringLiteral("answer")).toString();

        QString dispId = j.value(QStringLiteral("id")).isDouble()
                             ? QString::number(j.value(QStringLiteral("id")).toInt())
                             : j.value(QStringLiteral("id")).toString();
        if (j.contains(QStringLiteral("turn")))
            dispId += QStringLiteral(".") + QString::number(j.value(QStringLiteral("turn")).toInt());
        const QString status = pass ? QStringLiteral("通过") : QStringLiteral("不通过");
        md += QStringLiteral("## #%1 综合 %2  %3\n\n")
                  .arg(dispId, QString::number(ov, 'f', 2), status);
        md += QStringLiteral("**问题**：%1\n\n").arg(question);

        QString quoted = answer;
        quoted.replace(QStringLiteral("\n"), QStringLiteral("\n> "));
        md += QStringLiteral("**回答**：\n\n> %1\n\n").arg(quoted);

        const QJsonObject scores = j.value(QStringLiteral("scores")).toObject();
        QStringList dims;
        for (int k = 0; k < 5; ++k) {
            const QJsonObject d = scores.value(QString::fromLatin1(keys[k])).toObject();
            const QJsonValue sv = d.value(QStringLiteral("score"));
            dims << QStringLiteral("%1=%2")
                        .arg(QString::fromUtf8(labels[k]),
                             sv.isDouble() ? QString::number(sv.toInt()) : QStringLiteral("-"));
        }
        md += QStringLiteral("**各维度**：%1\n\n").arg(dims.join(QStringLiteral(" / ")));

        const QJsonArray missing = j.value(QStringLiteral("missing_points")).toArray();
        if (!missing.isEmpty()) {
            md += QStringLiteral("**未覆盖要点**：\n");
            for (const QJsonValue &m : missing)
                md += QStringLiteral("- %1\n").arg(m.toString());
            md += QStringLiteral("\n");
        }

        const QJsonArray weak = j.value(QStringLiteral("weaknesses")).toArray();
        if (!weak.isEmpty()) {
            md += QStringLiteral("**不足**：\n");
            for (const QJsonValue &w : weak)
                md += QStringLiteral("- %1\n").arg(w.toString());
            md += QStringLiteral("\n");
        }

        const QString judgeSummary = j.value(QStringLiteral("summary")).toString();
        if (!judgeSummary.isEmpty())
            md += QStringLiteral("**裁判总结**：%1\n\n").arg(judgeSummary);

        md += QStringLiteral("---\n\n");
    }

    if (failN == 0)
        md += QStringLiteral("_没有失败 case。_\n");

    QDir().mkpath(root + "/eval/reports");
    const QString outPath = root + "/eval/reports/report-" + runId + ".md";
    QFile of(outPath);
    if (!of.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        std::fprintf(stderr, "Cannot write report: %s\n", outPath.toUtf8().constData());
        return 0;
    }
    of.write(md.toUtf8());
    of.close();

    std::printf("Report: %s (%d failures)\n", outPath.toUtf8().constData(), failN);
    return failN > 0 ? failN : judged.size();
}

int EvalRunner::generateDashboard()
{
    const QString root = projectRoot();
    const QString tplPath = root + "/eval/dashboard_template.html";

    QFile tf(tplPath);
    if (!tf.open(QIODevice::ReadOnly | QIODevice::Text)) {
        std::fprintf(stderr, "Cannot open dashboard template: %s\n", tplPath.toUtf8().constData());
        return 1;
    }
    QString html = QString::fromUtf8(tf.readAll());
    tf.close();

    const QDir resultsDir(root + "/eval/results");
    const QStringList files = resultsDir.entryList({QStringLiteral("*.jsonl")},
                                                   QDir::Files, QDir::Name);

    QMap<QString, QJsonObject> runMap;
    QStringList order;
    for (const QString &fn : files) {
        if (fn.endsWith(QStringLiteral(".judged.jsonl"))
            || fn.startsWith(QStringLiteral("pairwise-")))
            continue;
        QFile f(resultsDir.filePath(fn));
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        while (!f.atEnd()) {
            const QByteArray line = f.readLine().trimmed();
            if (line.isEmpty())
                continue;
            const QJsonObject o = QJsonDocument::fromJson(line).object();
            const QString runId = o.value(QStringLiteral("run")).toString(fn);
            if (!runMap.contains(runId)) {
                QJsonObject r;
                r.insert(QStringLiteral("run"), runId);
                r.insert(QStringLiteral("model"), o.value(QStringLiteral("model")));
                r.insert(QStringLiteral("items"), QJsonArray());
                runMap.insert(runId, r);
                order.append(runId);
            }
            QJsonObject r = runMap.value(runId);
            QJsonArray items = r.value(QStringLiteral("items")).toArray();
            items.append(o);
            r.insert(QStringLiteral("items"), items);
            runMap.insert(runId, r);
        }
        f.close();
    }

    const QStringList judgedFiles = resultsDir.entryList(
        {QStringLiteral("*.judged.jsonl")}, QDir::Files, QDir::Name);
    for (const QString &fn : judgedFiles) {
        QFile jf(resultsDir.filePath(fn));
        if (!jf.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        while (!jf.atEnd()) {
            const QByteArray line = jf.readLine().trimmed();
            if (line.isEmpty())
                continue;
            const QJsonObject j = QJsonDocument::fromJson(line).object();
            const QString runId = j.value(QStringLiteral("run")).toString();
            if (!runMap.contains(runId))
                continue;
            QJsonObject r = runMap.value(runId);
            QJsonArray items = r.value(QStringLiteral("items")).toArray();
            for (int k = 0; k < items.size(); ++k) {
                QJsonObject it = items.at(k).toObject();
                if (it.value(QStringLiteral("id")) == j.value(QStringLiteral("id"))) {
                    it.insert(QStringLiteral("judge"), j);
                    items.replace(k, it);
                    break;
                }
            }
            r.insert(QStringLiteral("items"), items);
            runMap.insert(runId, r);
        }
        jf.close();
    }

    QJsonArray runs;
    for (int i = order.size() - 1; i >= 0; --i)
        runs.append(runMap.value(order.at(i)));

    const QString json = QString::fromUtf8(QJsonDocument(runs).toJson(QJsonDocument::Compact))
                             .replace(QStringLiteral("</"), QStringLiteral("<\\/"));
    html.replace(QStringLiteral("__RUNS_JSON__"), json);

    const auto readTextFile = [](const QString &p) -> QString {
        QFile f(p);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
            return QString();
        return QString::fromUtf8(f.readAll()).trimmed();
    };
    const QString sysPrompt = readTextFile(root + "/system_prompt.txt");
    const QString rubric = readTextFile(root + "/eval/rubric.md");
    const QString judgePrompt = readTextFile(root + "/eval/judge_prompt.txt");
    const QString sysHash = QString::fromLatin1(
        QCryptographicHash::hash(sysPrompt.toUtf8(), QCryptographicHash::Sha1).toHex().left(8));

    QJsonObject meta;
    meta.insert(QStringLiteral("system_prompt"), sysPrompt);
    meta.insert(QStringLiteral("rubric"), rubric);
    meta.insert(QStringLiteral("judge_prompt"), judgePrompt);
    meta.insert(QStringLiteral("system_prompt_hash"), sysHash);
    meta.insert(QStringLiteral("generated_at"),
                QDateTime::currentDateTime().toString(Qt::ISODate));
    const QString metaJson = QString::fromUtf8(QJsonDocument(meta).toJson(QJsonDocument::Compact))
                                 .replace(QStringLiteral("</"), QStringLiteral("<\\/"));
    html.replace(QStringLiteral("__META_JSON__"), metaJson);

    QJsonArray episodes;
    const QDir epDir(root + "/memory/episodes");
    const QStringList epFiles = epDir.entryList({QStringLiteral("*.json")},
                                                QDir::Files, QDir::Name);
    for (const QString &fn : epFiles) {
        QFile ef(epDir.filePath(fn));
        if (!ef.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        const QJsonObject e = QJsonDocument::fromJson(ef.readAll()).object();
        ef.close();
        if (!e.isEmpty())
            episodes.append(e);
    }
    QJsonArray episodesSorted;
    for (int i = episodes.size() - 1; i >= 0; --i)
        episodesSorted.append(episodes.at(i));
    const QString episodesJson =
        QString::fromUtf8(QJsonDocument(episodesSorted).toJson(QJsonDocument::Compact))
            .replace(QStringLiteral("</"), QStringLiteral("<\\/"));
    html.replace(QStringLiteral("__EPISODES_JSON__"), episodesJson);

    QJsonArray projects;
    const QDir prjDir(root + "/memory/projects");
    const QStringList prjFiles = prjDir.entryList({QStringLiteral("*.md")},
                                                  QDir::Files, QDir::Name);
    for (const QString &fn : prjFiles) {
        QFile pf(prjDir.filePath(fn));
        if (!pf.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        const QString content = QString::fromUtf8(pf.readAll());
        pf.close();

        QString name;
        const QStringList lines = content.split(QLatin1Char('\n'));
        for (const QString &line : lines) {
            if (line.startsWith(QStringLiteral("# "))) {
                name = line.mid(2).trimmed();
                break;
            }
        }
        if (name.isEmpty())
            name = QFileInfo(fn).completeBaseName();

        QJsonObject p;
        p.insert(QStringLiteral("file"), fn);
        p.insert(QStringLiteral("id"), QFileInfo(fn).completeBaseName());
        p.insert(QStringLiteral("name"), name);
        p.insert(QStringLiteral("content"), content);
        projects.append(p);
    }
    const QString projectsJson =
        QString::fromUtf8(QJsonDocument(projects).toJson(QJsonDocument::Compact))
            .replace(QStringLiteral("</"), QStringLiteral("<\\/"));
    html.replace(QStringLiteral("__PROJECTS_JSON__"), projectsJson);

    MemoryStore keywordStore;
    keywordStore.load();
    const QString suggestionsJson =
        QString::fromUtf8(QJsonDocument(keywordStore.keywordSuggestions())
                              .toJson(QJsonDocument::Compact))
            .replace(QStringLiteral("</"), QStringLiteral("<\\/"));
    html.replace(QStringLiteral("__KEYWORD_SUGGESTIONS__"), suggestionsJson);

    QJsonArray todos;
    {
        QFile tf(root + "/eval/todos.json");
        if (tf.open(QIODevice::ReadOnly | QIODevice::Text)) {
            const QJsonDocument doc = QJsonDocument::fromJson(tf.readAll());
            if (doc.isArray())
                todos = doc.array();
            tf.close();
        }
    }
    const QString todosJson =
        QString::fromUtf8(QJsonDocument(todos).toJson(QJsonDocument::Compact))
            .replace(QStringLiteral("</"), QStringLiteral("<\\/"));
    html.replace(QStringLiteral("__TODOS_JSON__"), todosJson);

    QJsonArray sessions;
    const QDir sessionDir(root + "/sessions");
    const QStringList sessionFiles = sessionDir.entryList({QStringLiteral("*.jsonl")},
                                                          QDir::Files, QDir::Name);
    for (int fi = sessionFiles.size() - 1; fi >= 0; --fi) {
        const QString fn = sessionFiles.at(fi);
        QFile sf(sessionDir.filePath(fn));
        if (!sf.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;

        QJsonArray pairs;
        QJsonArray errors;
        QJsonObject pending;
        bool hasPending = false;
        QString startTs;
        qint64 duration = 0;
        qint64 lastElapsed = 0;
        int asrCount = 0;
        int qCount = 0;
        int aCount = 0;
        int cCount = 0;

        auto attachCandidate = [&](const QString &text) {
            if (text.trimmed().isEmpty())
                return;
            if (hasPending) {
                QJsonArray arr = pending.value(QStringLiteral("candidate")).toArray();
                arr.append(text);
                pending.insert(QStringLiteral("candidate"), arr);
            } else if (!pairs.isEmpty()) {
                QJsonObject last = pairs.at(pairs.size() - 1).toObject();
                QJsonArray arr = last.value(QStringLiteral("candidate")).toArray();
                arr.append(text);
                last.insert(QStringLiteral("candidate"), arr);
                pairs.replace(pairs.size() - 1, last);
            }
        };

        while (!sf.atEnd()) {
            const QByteArray line = sf.readLine().trimmed();
            if (line.isEmpty())
                continue;
            const QJsonObject e = QJsonDocument::fromJson(line).object();
            const QString type = e.value(QStringLiteral("type")).toString();
            lastElapsed = static_cast<qint64>(e.value(QStringLiteral("elapsedMs")).toDouble());
            if (type == QStringLiteral("session_start")) {
                startTs = e.value(QStringLiteral("ts")).toString();
            } else if (type == QStringLiteral("asr")) {
                ++asrCount;
            } else if (type == QStringLiteral("question")) {
                if (hasPending)
                    pairs.append(pending);
                pending = QJsonObject{};
                pending.insert(QStringLiteral("n"), ++qCount);
                pending.insert(QStringLiteral("t"), lastElapsed);
                pending.insert(QStringLiteral("q"), e.value(QStringLiteral("text")).toString());
                hasPending = true;
            } else if (type == QStringLiteral("candidate_answer")) {
                ++cCount;
                attachCandidate(e.value(QStringLiteral("text")).toString());
            } else if (type == QStringLiteral("answer")) {
                ++aCount;
                if (hasPending) {
                    pending.insert(QStringLiteral("a"), e.value(QStringLiteral("text")).toString());
                    pending.insert(QStringLiteral("delayMs"),
                                   lastElapsed - pending.value(QStringLiteral("t")).toDouble());
                    pending.insert(QStringLiteral("usage"),
                                   e.value(QStringLiteral("usage")).toObject());
                    pairs.append(pending);
                    hasPending = false;
                }
            } else if (type == QStringLiteral("error")) {
                errors.append(e.value(QStringLiteral("text")).toString());
            } else if (type == QStringLiteral("session_end")) {
                duration = lastElapsed;
            }
        }
        sf.close();
        if (hasPending)
            pairs.append(pending);
        if (duration <= 0)
            duration = lastElapsed;

        QJsonObject session;
        session.insert(QStringLiteral("id"), QFileInfo(fn).completeBaseName());
        session.insert(QStringLiteral("file"), fn);
        session.insert(QStringLiteral("startTs"), startTs);
        session.insert(QStringLiteral("durationMs"), duration);
        session.insert(QStringLiteral("pairs"), pairs);
        session.insert(QStringLiteral("errors"), errors);
        QJsonObject stats;
        stats.insert(QStringLiteral("questions"), qCount);
        stats.insert(QStringLiteral("answers"), aCount);
        stats.insert(QStringLiteral("candidateAnswers"), cCount);
        stats.insert(QStringLiteral("asr"), asrCount);
        stats.insert(QStringLiteral("errors"), errors.size());
        session.insert(QStringLiteral("stats"), stats);
        sessions.append(session);
    }
    const QString sessionsJson =
        QString::fromUtf8(QJsonDocument(sessions).toJson(QJsonDocument::Compact))
            .replace(QStringLiteral("</"), QStringLiteral("<\\/"));
    html.replace(QStringLiteral("__SESSIONS_JSON__"), sessionsJson);

    const QString outPath = root + "/eval/dashboard.html";
    QFile of(outPath);
    if (!of.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        std::fprintf(stderr, "Cannot write dashboard: %s\n", outPath.toUtf8().constData());
        return 1;
    }
    of.write(html.toUtf8());
    of.close();

    std::printf("Dashboard: %s\n", outPath.toUtf8().constData());
    return 0;
}
