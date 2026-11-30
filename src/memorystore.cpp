#include "memorystore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QStringList>

static QString projectRootDir()
{
    const QString appDir = QCoreApplication::applicationDirPath();
    if (QFileInfo::exists(appDir + "/../CMakeLists.txt"))
        return QDir::cleanPath(appDir + "/..");
    if (QFileInfo::exists(QDir::currentPath() + "/CMakeLists.txt"))
        return QDir::cleanPath(QDir::currentPath());
    return QDir::cleanPath(appDir + "/..");
}

static QStringList jsonStringList(const QJsonValue &v)
{
    QStringList out;
    if (v.isArray()) {
        for (const QJsonValue &x : v.toArray())
            out << x.toString();
    } else if (v.isString()) {
        out << v.toString();
    }
    return out;
}

MemoryStore::MemoryStore() = default;

bool MemoryStore::load()
{
    const QString root = projectRootDir();
    m_profileBlock.clear();
    m_projects.clear();

    QFile pf(root + "/memory/profile.json");
    if (pf.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QJsonObject p = QJsonDocument::fromJson(pf.readAll()).object();
        pf.close();
        if (!p.isEmpty()) {
            QStringList lines;
            const QString role = p.value(QStringLiteral("target_role")).toString();
            if (!role.isEmpty())
                lines << QStringLiteral("- 目标：") + role;

            const QJsonObject edu = p.value(QStringLiteral("education")).toObject();
            if (!edu.isEmpty()) {
                const QString school = edu.value(QStringLiteral("school")).toString();
                const QString major = edu.value(QStringLiteral("major")).toString();
                const QString degree = edu.value(QStringLiteral("degree")).toString();
                const QString grad = edu.value(QStringLiteral("graduation")).toString();
                QString e = QStringList{school, major, degree, grad}.join(QStringLiteral(" / "));
                e.replace(QStringLiteral(" /  / "), QStringLiteral(" / "));
                if (!e.trimmed().isEmpty())
                    lines << QStringLiteral("- 教育：") + e;
            }

            const QJsonObject skills = p.value(QStringLiteral("skills")).toObject();
            QStringList sk;
            for (auto it = skills.constBegin(); it != skills.constEnd(); ++it) {
                const QStringList v = jsonStringList(it.value());
                if (!v.isEmpty())
                    sk << v.mid(0, 6).join(QStringLiteral("、"));
            }
            if (!sk.isEmpty())
                lines << QStringLiteral("- 技能：") + sk.join(QStringLiteral("；"));

            QStringList pn;
            for (const QJsonValue &pv : p.value(QStringLiteral("projects")).toArray())
                pn << pv.toObject().value(QStringLiteral("name")).toString();
            if (!pn.isEmpty())
                lines << QStringLiteral("- 项目：") + pn.join(QStringLiteral("；"));

            if (!lines.isEmpty()) {
                m_profileBlock = QStringLiteral("【我的背景（简历初稿，未经完全核实）】\n")
                                 + lines.join(QStringLiteral("\n"));
                if (m_profileBlock.size() > 1500)
                    m_profileBlock = m_profileBlock.left(1500);
            }
        }
    }

    const QDir pd(root + "/memory/projects");
    const QStringList files = pd.entryList({QStringLiteral("*.md")}, QDir::Files, QDir::Name);
    for (const QString &fn : files) {
        QFile f(pd.filePath(fn));
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        const QString card = QString::fromUtf8(f.readAll()).trimmed();
        f.close();
        if (card.isEmpty())
            continue;
        Project proj;
        proj.id = QFileInfo(fn).completeBaseName();
        proj.card = card;
        for (const QString &line : card.split(QLatin1Char('\n'))) {
            if (line.startsWith(QStringLiteral("# "))) {
                proj.name = line.mid(2).trimmed();
                break;
            }
        }
        if (proj.name.isEmpty())
            proj.name = proj.id;
        m_projects.append(proj);
    }
    return !m_profileBlock.isEmpty() || !m_projects.isEmpty();
}

QString MemoryStore::projectBlockFor(const QString &question) const
{
    if (question.trimmed().isEmpty() || m_projects.isEmpty())
        return QString();

    static const QMap<QString, QStringList> aliases = {
        {QStringLiteral("binance-alert-agent"),
         {QStringLiteral("告警"), QStringLiteral("根因")}},
        {QStringLiteral("binance-fin-recon"),
         {QStringLiteral("对账"), QStringLiteral("fin-recon")}},
        {QStringLiteral("binance-ctms"),
         {QStringLiteral("CTMS"), QStringLiteral("明细账"), QStringLiteral("交易明细")}},
        {QStringLiteral("binance-tms-ai-test"),
         {QStringLiteral("Tms"), QStringLiteral("自动化测试")}},
        {QStringLiteral("baidu-wenku"),
         {QStringLiteral("文库"), QStringLiteral("Genflow"), QStringLiteral("分享页")}},
        {QStringLiteral("nio-powergo"),
         {QStringLiteral("PowerGo"), QStringLiteral("蔚来"), QStringLiteral("能源云")}},
        {QStringLiteral("iflytek-talent"),
         {QStringLiteral("人才呀"), QStringLiteral("讯飞"), QStringLiteral("Monorepo")}},
    };

    QStringList blocks;
    for (const Project &p : m_projects) {
        bool hit = false;
        const QStringList keys = aliases.value(p.id);
        for (const QString &k : keys) {
            if (question.contains(k, Qt::CaseInsensitive)) {
                hit = true;
                break;
            }
        }
        if (!hit && !p.name.isEmpty() && question.contains(p.name))
            hit = true;
        if (!hit)
            continue;

        QString card = p.card;
        if (card.size() > 3500)
            card = card.left(3500);
        blocks << QStringLiteral("【相关项目卡：") + p.name + QStringLiteral("】\n") + card;
        if (blocks.size() >= 2)
            break;
    }
    return blocks.join(QStringLiteral("\n\n"));
}
