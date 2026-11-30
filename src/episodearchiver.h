#pragma once
#include <QString>

#include "config.h"

class EpisodeArchiver {
public:
    explicit EpisodeArchiver(const Config &cfg);

    bool archive(const QString &sessionPath);

private:
    Config m_cfg;
};
