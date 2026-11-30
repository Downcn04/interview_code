#pragma once
#include <QString>

#include "config.h"

class EvalRunner {
public:
    explicit EvalRunner(const Config &cfg);

    int run(const QString &questionsPath = QString());
    int judge(const QString &resultsPath = QString());
    int pairwise(const QString &fileA = QString(), const QString &fileB = QString());
    int report(const QString &judgedPath = QString());

    static int generateDashboard();
    static QString projectRoot();

private:
    Config m_cfg;
};
