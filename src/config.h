#pragma once
#include <QString>

struct Config {
    QString aiBaseUrl;
    QString aiApiKey;
    QString aiModel;
    QString audioSource;
    QString audioInput;
    QString loopbackDevice;
    QString aliyunAppKey;
    QString aliyunAkId;
    QString aliyunAkSecret;
    QString aliyunRegion;
    QString aliyunToken;
    QString aliyunWsUrl;
    QString judgeBaseUrl;
    QString judgeApiKey;
    QString judgeModel;
    QString systemPrompt;
    bool candidateAsr = true;
    int historyTurns = 8;
    int historyTokenBudget = 6000;
    int turnDebounceMs = 900;
    int turnNormalMs = 1800;
    int turnMaxWaitMs = 25000;

    static Config load();
};
