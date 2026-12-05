#pragma once
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

class MemoryStore {
public:
    MemoryStore();

    bool load();
    QString projectIndexBlock() const;
    QString projectBlockFor(const QString &question) const;
    QString contextForQuestion(const QString &question) const;
    QString weakPointsBlock() const;
    QJsonObject keywordSuggestions() const;
    int projectCount() const { return m_projects.size(); }
    int weakPointCount() const { return m_weakPoints.size(); }

private:
    struct Project {
        QString file;
        QString id;
        QString name;
        QString summary;
        QStringList keywords;
        QString card;
    };

    QVector<Project> m_projects;
    QStringList m_weakPoints;
};
