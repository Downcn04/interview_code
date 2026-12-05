#include "memorystore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QPair>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace {

QString projectRootDir()
{
    const QString appDir = QCoreApplication::applicationDirPath();
    if (QFileInfo::exists(appDir + "/../CMakeLists.txt"))
        return QDir::cleanPath(appDir + "/..");
    if (QFileInfo::exists(QDir::currentPath() + "/CMakeLists.txt"))
        return QDir::cleanPath(QDir::currentPath());
    return QDir::cleanPath(appDir + "/..");
}

QString stripMarkdown(QString s)
{
    s = s.trimmed();
    while (s.startsWith(QLatin1Char('#')))
        s = s.mid(1).trimmed();
    if (s.startsWith(QStringLiteral("- ")))
        s = s.mid(2).trimmed();
    if (s.startsWith(QLatin1Char('>')))
        s = s.mid(1).trimmed();
    s.remove(QStringLiteral("**"));
    s.remove(QLatin1Char('`'));
    return s.trimmed();
}

QStringList splitList(const QString &value)
{
    QString s = value.trimmed();
    if (s.startsWith(QLatin1Char('[')) && s.endsWith(QLatin1Char(']')))
        s = s.mid(1, s.size() - 2);
    s.replace(QStringLiteral("，"), QStringLiteral(","));
    s.replace(QStringLiteral("、"), QStringLiteral(","));
    s.replace(QStringLiteral("；"), QStringLiteral(","));
    s.replace(QLatin1Char(';'), QLatin1Char(','));

    QStringList out;
    for (QString item : s.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        item = item.trimmed();
        if (item.size() >= 2
            && ((item.startsWith(QLatin1Char('"')) && item.endsWith(QLatin1Char('"')))
                || (item.startsWith(QLatin1Char('\'')) && item.endsWith(QLatin1Char('\''))))) {
            item = item.mid(1, item.size() - 2).trimmed();
        }
        if (!item.isEmpty())
            out << item;
    }
    return out;
}

void parseFrontMatter(const QString &raw, QString *body, QMap<QString, QString> *fm)
{
    const QStringList lines = raw.split(QLatin1Char('\n'));
    int end = -1;
    if (!lines.isEmpty() && lines.first().trimmed() == QStringLiteral("---")) {
        for (int i = 1; i < lines.size(); ++i) {
            if (lines.at(i).trimmed() == QStringLiteral("---")) {
                end = i;
                break;
            }
        }
    }
    if (end < 0) {
        *body = raw.trimmed();
        return;
    }

    QString listKey;
    for (int i = 1; i < end; ++i) {
        const QString line = lines.at(i).trimmed();
        if (line.isEmpty())
            continue;
        if (line.startsWith(QStringLiteral("- ")) && !listKey.isEmpty()) {
            const QString value = line.mid(2).trimmed();
            if (!value.isEmpty()) {
                QString old = fm->value(listKey);
                if (!old.isEmpty())
                    old += QLatin1Char(',');
                fm->insert(listKey, old + value);
            }
            continue;
        }
        const int pos = line.indexOf(QLatin1Char(':'));
        if (pos <= 0) {
            listKey.clear();
            continue;
        }
        const QString key = line.left(pos).trimmed().toLower();
        const QString value = line.mid(pos + 1).trimmed();
        fm->insert(key, value);
        listKey = value.isEmpty() ? key : QString();
    }
    *body = lines.mid(end + 1).join(QLatin1Char('\n')).trimmed();
}

bool containsKeyword(const QString &text, const QString &key)
{
    if (key.size() < 2)
        return false;
    const bool ascii = key.at(0).unicode() < 128 && key.at(0).isLetterOrNumber();
    if (!ascii)
        return text.contains(key, Qt::CaseInsensitive);

    auto wordChar = [](QChar c) {
        return !c.isNull() && c.unicode() < 128
            && (c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('+')
                || c == QLatin1Char('#') || c == QLatin1Char('.'));
    };

    int from = 0;
    while (true) {
        const int idx = text.indexOf(key, from, Qt::CaseInsensitive);
        if (idx < 0)
            return false;
        const QChar left = idx > 0 ? text.at(idx - 1) : QChar();
        const QChar right = idx + key.size() < text.size()
            ? text.at(idx + key.size()) : QChar();
        if (!wordChar(left) && !wordChar(right))
            return true;
        from = idx + 1;
    }
}

QString titleOf(const QString &body, const QString &fallback)
{
    for (const QString &line : body.split(QLatin1Char('\n'))) {
        if (line.startsWith(QStringLiteral("# ")))
            return line.mid(2).trimmed();
    }
    return fallback;
}

QString summaryOf(const QString &body, const QString &fmSummary)
{
    if (!fmSummary.trimmed().isEmpty())
        return stripMarkdown(fmSummary);

    bool inOneLine = false;
    for (const QString &line : body.split(QLatin1Char('\n'))) {
        const QString t = line.trimmed();
        if (t.startsWith(QStringLiteral("## "))) {
            if (inOneLine)
                break;
            inOneLine = t.contains(QStringLiteral("一句话"));
            continue;
        }
        if (inOneLine) {
            const QString s = stripMarkdown(t);
            if (!s.isEmpty())
                return s;
        }
    }

    bool afterTitle = false;
    for (const QString &line : body.split(QLatin1Char('\n'))) {
        const QString t = line.trimmed();
        if (t.startsWith(QStringLiteral("# "))) {
            afterTitle = true;
            continue;
        }
        if (!afterTitle || t.isEmpty() || t.startsWith(QStringLiteral("## "))
            || t.startsWith(QLatin1Char('>'))) {
            continue;
        }
        const QString s = stripMarkdown(t);
        if (!s.isEmpty())
            return s;
    }
    return QString();
}

QVector<QPair<QString, QString>> sectionsOf(const QString &card)
{
    QVector<QPair<QString, QString>> out;
    QString title;
    QStringList body;
    auto flush = [&]() {
        if (!title.isEmpty())
            out.append(qMakePair(title, body.join(QLatin1Char('\n')).trimmed()));
        body.clear();
    };
    for (const QString &line : card.split(QLatin1Char('\n'))) {
        if (line.startsWith(QStringLiteral("## "))) {
            flush();
            title = line.mid(3).trimmed();
        } else if (!title.isEmpty()) {
            body << line;
        }
    }
    flush();
    return out;
}

bool isGenericKeyword(const QString &keyword)
{
    static const QSet<QString> generic = {
        QStringLiteral("the"), QStringLiteral("and"), QStringLiteral("for"),
        QStringLiteral("with"), QStringLiteral("from"), QStringLiteral("this"),
        QStringLiteral("that"), QStringLiteral("are"), QStringLiteral("was"),
        QStringLiteral("were"), QStringLiteral("has"), QStringLiteral("have"),
        QStringLiteral("not"), QStringLiteral("but"), QStringLiteral("you"),
        QStringLiteral("your"), QStringLiteral("can"), QStringLiteral("will"),
        QStringLiteral("into"), QStringLiteral("only"), QStringLiteral("more"),
        QStringLiteral("than"), QStringLiteral("then"), QStringLiteral("when"),
        QStringLiteral("what"), QStringLiteral("which"), QStringLiteral("how"),
        QStringLiteral("why"), QStringLiteral("all"), QStringLiteral("any"),
        QStringLiteral("use"), QStringLiteral("used"), QStringLiteral("using"),
        QStringLiteral("via"), QStringLiteral("per"), QStringLiteral("out"),
        QStringLiteral("off"), QStringLiteral("on"), QStringLiteral("in"),
        QStringLiteral("to"), QStringLiteral("of"), QStringLiteral("is"),
        QStringLiteral("be"), QStringLiteral("as"), QStringLiteral("at"),
        QStringLiteral("by"), QStringLiteral("or"), QStringLiteral("an"),
        QStringLiteral("a"), QStringLiteral("it"), QStringLiteral("its"),
        QStringLiteral("we"), QStringLiteral("our"), QStringLiteral("they"),
        QStringLiteral("their"), QStringLiteral("if"), QStringLiteral("so"),
        QStringLiteral("do"), QStringLiteral("does"), QStringLiteral("did"),
        QStringLiteral("also"), QStringLiteral("should"), QStringLiteral("would"),
        QStringLiteral("could"), QStringLiteral("may"), QStringLiteral("might"),
        QStringLiteral("must"), QStringLiteral("no"), QStringLiteral("yes"),
        QStringLiteral("draft"), QStringLiteral("review"), QStringLiteral("updated"),
        QStringLiteral("confirmed"), QStringLiteral("cr"), QStringLiteral("owner"),
        QStringLiteral("binance"), QStringLiteral("baidu"), QStringLiteral("nio"),
        QStringLiteral("iflytek"), QStringLiteral("test"), QStringLiteral("error"),
        QStringLiteral("rule"), QStringLiteral("sub"), QStringLiteral("api"),
        QStringLiteral("db"), QStringLiteral("ui"), QStringLiteral("js"),
        QStringLiteral("ts"),
        QStringLiteral("项目"), QStringLiteral("系统"), QStringLiteral("平台"),
        QStringLiteral("能力"), QStringLiteral("设计"), QStringLiteral("实现"),
        QStringLiteral("问题"), QStringLiteral("结果"), QStringLiteral("指标"),
        QStringLiteral("架构"), QStringLiteral("流程"), QStringLiteral("方案"),
        QStringLiteral("业务"), QStringLiteral("数据"), QStringLiteral("功能"),
        QStringLiteral("开发"), QStringLiteral("负责"), QStringLiteral("参与"),
        QStringLiteral("支持"), QStringLiteral("保证"), QStringLiteral("通过"),
        QStringLiteral("使用"), QStringLiteral("基于"), QStringLiteral("一个"),
        QStringLiteral("我们"), QStringLiteral("我的"), QStringLiteral("角色"),
        QStringLiteral("状态"), QStringLiteral("权衡"), QStringLiteral("难点"),
        QStringLiteral("踩坑"), QStringLiteral("背景"), QStringLiteral("目标"),
        QStringLiteral("一句话"), QStringLiteral("常见"), QStringLiteral("追问"),
        QStringLiteral("待补"), QStringLiteral("确认"), QStringLiteral("关键决策"),
        QStringLiteral("技术栈"), QStringLiteral("实现状态"), QStringLiteral("未确认"),
        QStringLiteral("同意"), QStringLiteral("改后执行"), QStringLiteral("看起来一样"),
        QStringLiteral("看起来合理"), QStringLiteral("原则"), QStringLiteral("验证思路"),
        QStringLiteral("变化频率"), QStringLiteral("变更主体"), QStringLiteral("xx"),
        QStringLiteral("vs"), QStringLiteral("action"), QStringLiteral("state"),
        QStringLiteral("service"), QStringLiteral("run"), QStringLiteral("组件"),
        QStringLiteral("原则 + 验证思路"),
        QStringLiteral("声明式用例 / 交互原语 / 确定性执行"),
        QStringLiteral("变化频率 × 变更主体"),
        QStringLiteral("被证否/停滞+无区分性下一步"),
    };
    return generic.contains(keyword.trimmed().toLower());
}

void addKeyword(QStringList *out, QSet<QString> *seen, const QString &raw)
{
    QString k = stripMarkdown(raw);
    while (k.endsWith(QLatin1Char('.')) || k.endsWith(QStringLiteral("。"))
           || k.endsWith(QLatin1Char(';')) || k.endsWith(QStringLiteral("；"))
           || k.endsWith(QLatin1Char(',')) || k.endsWith(QStringLiteral("，"))) {
        k.chop(1);
    }
    k = k.trimmed();
    if (k.size() < 2 || k.size() > 20 || isGenericKeyword(k))
        return;
    if (QRegularExpression(QStringLiteral("^v?\\d+(\\.\\d+)+$"),
                           QRegularExpression::CaseInsensitiveOption)
            .match(k).hasMatch()) {
        return;
    }
    const QString key = k.toLower();
    if (seen->contains(key))
        return;
    seen->insert(key);
    out->append(k);
}

QStringList suggestKeywords(const QString &name, const QString &card,
                            const QStringList &existing)
{
    QStringList out;
    QSet<QString> seen;
    for (const QString &k : existing)
        addKeyword(&out, &seen, k);

    QString base = name;
    base.remove(QRegularExpression(QStringLiteral("[（(][^）)]*[）)]")));
    addKeyword(&out, &seen, base);
    for (const QString &part : base.split(QRegularExpression(QStringLiteral("[\\s/：:+]+")),
                                           Qt::SkipEmptyParts)) {
        addKeyword(&out, &seen, part);
    }

    for (const auto &sec : sectionsOf(card)) {
        if (!sec.first.contains(QStringLiteral("技术栈")))
            continue;
        for (const QString &part : sec.second.split(
                 QRegularExpression(QStringLiteral("[\\s、,，；;]+")), Qt::SkipEmptyParts)) {
            addKeyword(&out, &seen, part);
        }
    }

    const QRegularExpression code(QStringLiteral("`([^`]{2,40})`"));
    const QRegularExpression quote1(QStringLiteral("「([^」]{2,30})」"));
    const QRegularExpression quote2(QStringLiteral("“([^”]{2,30})”"));
    for (const QRegularExpression *re : {&code, &quote1, &quote2}) {
        auto it = re->globalMatch(card);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            addKeyword(&out, &seen, m.captured(1));
        }
    }

    const QRegularExpression english(QStringLiteral("[A-Za-z][A-Za-z0-9+#./_-]{1,}"));
    auto it = english.globalMatch(card);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        QString token = m.captured(0);
        while (token.endsWith(QLatin1Char('.')) || token.endsWith(QLatin1Char('/'))
               || token.endsWith(QLatin1Char('-')) || token.endsWith(QLatin1Char('_'))) {
            token.chop(1);
        }
        addKeyword(&out, &seen, token);
    }

    if (out.size() > 24)
        out = out.mid(0, 24);
    return out;
}

QStringList loadWeakPoints(const QString &root)
{
    struct Episode {
        QString date;
        QStringList weak;
    };

    QVector<Episode> episodes;
    const QDir dir(root + "/memory/episodes");
    const QStringList files = dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    for (const QString &fn : files) {
        QFile f(dir.filePath(fn));
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        f.close();

        QStringList weak;
        for (const QJsonValue &v : o.value(QStringLiteral("weak_points")).toArray()) {
            QString text = v.toString().trimmed();
            if (text.size() < 2)
                continue;
            if (text.size() > 120)
                text = text.left(120) + QStringLiteral("…");
            weak << text;
        }
        if (weak.isEmpty())
            continue;
        episodes.append(Episode{o.value(QStringLiteral("date")).toString(), weak});
    }

    std::sort(episodes.begin(), episodes.end(), [](const Episode &a, const Episode &b) {
        return a.date > b.date;
    });

    QStringList out;
    QSet<QString> seen;
    for (const Episode &ep : episodes) {
        for (const QString &w : ep.weak) {
            const QString key = w.toLower();
            if (seen.contains(key))
                continue;
            seen.insert(key);
            out << w;
            if (out.size() >= 8)
                return out;
        }
    }
    return out;
}

} // namespace

MemoryStore::MemoryStore() = default;

bool MemoryStore::load()
{
    const QString root = projectRootDir();
    m_projects.clear();
    m_weakPoints = loadWeakPoints(root);

    const QDir pd(root + "/memory/projects");
    const QStringList files = pd.entryList({QStringLiteral("*.md")}, QDir::Files, QDir::Name);
    for (const QString &fn : files) {
        QFile f(pd.filePath(fn));
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        const QString raw = QString::fromUtf8(f.readAll()).trimmed();
        f.close();
        if (raw.isEmpty())
            continue;

        QString body;
        QMap<QString, QString> fm;
        parseFrontMatter(raw, &body, &fm);
        if (body.isEmpty())
            continue;

        Project proj;
        proj.file = fn;
        proj.id = QFileInfo(fn).completeBaseName();
        proj.card = body;
        proj.name = fm.value(QStringLiteral("name")).trimmed();
        if (proj.name.isEmpty())
            proj.name = titleOf(body, proj.id);

        proj.summary = summaryOf(body, fm.value(QStringLiteral("summary")));
        if (proj.summary.size() > 120)
            proj.summary = proj.summary.left(120) + QStringLiteral("…");

        QString kws = fm.value(QStringLiteral("keywords"));
        const QString aliases = fm.value(QStringLiteral("aliases"));
        if (!aliases.isEmpty()) {
            if (!kws.isEmpty())
                kws += QLatin1Char(',');
            kws += aliases;
        }
        proj.keywords = splitList(kws);
        if (proj.keywords.isEmpty())
            proj.keywords << proj.id;

        m_projects.append(proj);
    }
    return !m_projects.isEmpty();
}

QString MemoryStore::projectIndexBlock() const
{
    if (m_projects.isEmpty())
        return QString();

    QStringList lines;
    lines << QStringLiteral("【项目索引（只用于判断该聊哪个项目，未展开细节）】");
    for (const Project &p : m_projects) {
        QString line = QStringLiteral("- ") + p.name;
        QString summary = p.summary;
        if (summary.size() > 80)
            summary = summary.left(80) + QStringLiteral("…");
        if (!summary.isEmpty())
            line += QStringLiteral("：") + summary;
        if (!p.keywords.isEmpty()) {
            const QStringList kw = p.keywords.mid(0, 12);
            line += QStringLiteral("（关键词：") + kw.join(QStringLiteral("、")) + QStringLiteral("）");
        }
        lines << line;
    }

    QString out = lines.join(QLatin1Char('\n'));
    if (out.size() > 1600)
        out = out.left(1600) + QStringLiteral("\n…");
    return out;
}

QString MemoryStore::projectBlockFor(const QString &question) const
{
    const QString q = question.trimmed();
    if (q.isEmpty() || m_projects.isEmpty())
        return QString();

    QVector<QPair<int, int>> ranked;
    for (int i = 0; i < m_projects.size(); ++i) {
        const Project &p = m_projects.at(i);
        int score = 0;
        if (q.contains(p.name, Qt::CaseInsensitive))
            score += 100;
        if (q.contains(p.id, Qt::CaseInsensitive))
            score += 50;
        for (const QString &k : p.keywords) {
            if (containsKeyword(q, k))
                score += k.size();
        }
        if (score > 0)
            ranked.append(qMakePair(score, i));
    }
    if (ranked.isEmpty())
        return QString();

    std::sort(ranked.begin(), ranked.end(),
              [](const QPair<int, int> &a, const QPair<int, int> &b) {
                  return a.first > b.first;
              });

    const bool challenge = q.contains(QStringLiteral("挑战"))
        || q.contains(QStringLiteral("难点"))
        || q.contains(QStringLiteral("踩坑"))
        || q.contains(QStringLiteral("问题"))
        || q.contains(QStringLiteral("故障"));
    const bool role = q.contains(QStringLiteral("角色"))
        || q.contains(QStringLiteral("负责"))
        || q.contains(QStringLiteral("主导"))
        || q.contains(QStringLiteral("贡献"));

    QStringList blocks;
    for (int n = 0; n < ranked.size() && blocks.size() < 2; ++n) {
        const Project &p = m_projects.at(ranked.at(n).second);

        const auto sections = sectionsOf(p.card);

        QStringList parts;
        parts << QStringLiteral("【相关项目卡：") + p.name + QStringLiteral("】");
        for (const auto &sec : sections) {
            const QString &t = sec.first;
            bool include = t.contains(QStringLiteral("一句话"))
                || t.contains(QStringLiteral("架构"))
                || t.contains(QStringLiteral("关键设计"))
                || t.contains(QStringLiteral("决策"))
                || t.contains(QStringLiteral("指标"))
                || t.contains(QStringLiteral("结果"))
                || t.contains(QStringLiteral("实现状态"));
            if (t.contains(QStringLiteral("难点")) || t.contains(QStringLiteral("踩坑")))
                include = challenge;
            if (t.contains(QStringLiteral("角色")))
                include = role;
            if (t.contains(QStringLiteral("待补")) || t.contains(QStringLiteral("未确认"))
                || t.contains(QStringLiteral("常见追问"))) {
                include = false;
            }
            if (include && !sec.second.isEmpty())
                parts << QStringLiteral("## ") + t + QLatin1Char('\n') + sec.second;
        }

        if (parts.size() == 1) {
            QString fallback = p.card;
            if (fallback.size() > 2200)
                fallback = fallback.left(2200) + QStringLiteral("\n…");
            parts << fallback;
        }

        QString block = parts.join(QStringLiteral("\n\n"));
        if (block.size() > 2400)
            block = block.left(2400) + QStringLiteral("\n…");
        blocks << block;
    }
    return blocks.join(QStringLiteral("\n\n"));
}

QJsonObject MemoryStore::keywordSuggestions() const
{
    QJsonObject out;
    for (const Project &p : m_projects) {
        QJsonObject item;
        item.insert(QStringLiteral("name"), p.name);
        item.insert(QStringLiteral("existing"), QJsonArray::fromStringList(p.keywords));
        item.insert(QStringLiteral("suggested"),
                    QJsonArray::fromStringList(suggestKeywords(p.name, p.card, p.keywords)));
        out.insert(p.file, item);
    }
    return out;
}

QString MemoryStore::weakPointsBlock() const
{
    if (m_weakPoints.isEmpty())
        return QString();

    QStringList lines;
    lines << QStringLiteral("【最近面试弱项（来自 episode；回答时优先补足，不要主动罗列）】");
    for (const QString &w : m_weakPoints)
        lines << QStringLiteral("- ") + w;

    QString out = lines.join(QLatin1Char('\n'));
    if (out.size() > 900)
        out = out.left(900) + QStringLiteral("\n…");
    return out;
}

QString MemoryStore::contextForQuestion(const QString &question) const
{
    QStringList parts;
    const QString weak = weakPointsBlock();
    const QString index = projectIndexBlock();
    const QString cards = projectBlockFor(question);
    if (!weak.isEmpty())
        parts << weak;
    if (!index.isEmpty())
        parts << index;
    if (!cards.isEmpty())
        parts << cards;
    return parts.join(QStringLiteral("\n\n"));
}
