#pragma once
#include <QString>
#include <QVector>

class MemoryStore {
public:
    MemoryStore();

    bool load();
    QString baseContext() const { return m_profileBlock; }
    QString projectBlockFor(const QString &question) const;
    int projectCount() const { return m_projects.size(); }

private:
    struct Project {
        QString id;
        QString name;
        QString card;
    };

    QVector<Project> m_projects;
    QString m_profileBlock;
};
