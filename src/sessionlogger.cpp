#include "sessionlogger.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QDateTime>
#include <QJsonDocument>

static QString projectRootDir()
{
    const QString appDir = QCoreApplication::applicationDirPath();
    if (QFileInfo::exists(appDir + "/../CMakeLists.txt"))
        return QDir::cleanPath(appDir + "/..");
    if (QFileInfo::exists(QDir::currentPath() + "/CMakeLists.txt"))
        return QDir::cleanPath(QDir::currentPath());
    return QDir::cleanPath(appDir + "/..");
}

SessionLogger::SessionLogger() = default;

SessionLogger::~SessionLogger()
{
    finish();
}

bool SessionLogger::start()
{
    if (m_active)
        return true;

    const QString dir = projectRootDir() + "/sessions";
    if (!QDir().mkpath(dir))
        return false;

    const QString name = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))
                         + QStringLiteral(".jsonl");
    m_path = dir + "/" + name;

    m_file.setFileName(m_path);
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
        return false;

    m_timer.start();
    m_active = true;
    log(QStringLiteral("session_start"), QJsonObject{{QStringLiteral("path"), m_path}});
    return true;
}

void SessionLogger::log(const QString &type, const QJsonObject &data)
{
    if (!m_active || !m_file.isOpen())
        return;

    QJsonObject rec = data;
    rec.insert(QStringLiteral("ts"), QDateTime::currentDateTime().toString(Qt::ISODateWithMs));
    rec.insert(QStringLiteral("type"), type);
    rec.insert(QStringLiteral("elapsedMs"), static_cast<double>(m_timer.elapsed()));

    m_file.write(QJsonDocument(rec).toJson(QJsonDocument::Compact));
    m_file.write("\n");
    m_file.flush();
}

void SessionLogger::finish()
{
    if (!m_active)
        return;
    log(QStringLiteral("session_end"));
    m_active = false;
    if (m_file.isOpen())
        m_file.close();
}
