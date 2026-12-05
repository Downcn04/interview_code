#include "mainwindow.h"

#include <QFrame>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QTextEdit>
#include <QPushButton>
#include <QMouseEvent>
#include <QShowEvent>
#include <QTimer>
#include <QApplication>
#include <QCloseEvent>
#include <QJsonObject>

#include "asrbackend.h"
#include "aliyunasr.h"
#include "turnassembler.h"
#include "sessionlogger.h"
#include "episodearchiver.h"
#include "memorystore.h"
#include "aiclient.h"
#include "config.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

MainWindow::MainWindow(const Config &cfg, QWidget *parent)
    : QWidget(parent)
    , m_cfg(cfg)
{
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
    setAttribute(Qt::WA_TranslucentBackground, true);
    resize(540, 500);

    buildUi();

    m_memory = new MemoryStore();
    m_memory->load();

    m_asr = new AliyunAsr(cfg.aliyunAppKey, cfg.aliyunAkId, cfg.aliyunAkSecret,
                          cfg.aliyunRegion, cfg.aliyunToken, cfg.aliyunWsUrl,
                          cfg.audioSource, cfg.audioInput, cfg.loopbackDevice, this);
    m_asrCandidate = new AliyunAsr(cfg.aliyunAppKey, cfg.aliyunAkId, cfg.aliyunAkSecret,
                                   cfg.aliyunRegion, cfg.aliyunToken, cfg.aliyunWsUrl,
                                   QStringLiteral("mic"), cfg.audioInput, QString(), this);
    m_ai = new AIClient(cfg.aiBaseUrl, cfg.aiApiKey, cfg.aiModel, cfg.systemPrompt,
                        cfg.historyTokenBudget, this);
    m_assembler = new TurnAssembler(cfg.turnDebounceMs, cfg.turnNormalMs,
                                    cfg.turnMaxWaitMs, this);

    connect(m_asr, &AsrBackend::textRecognized, this, [this](const QString &text) {
        appendLog(QStringLiteral("[识别] %1").arg(text), QStringLiteral("#7fd1ff"));
        if (m_session)
            m_session->log(QStringLiteral("asr"), {{QStringLiteral("text"), text}});
        m_assembler->push(text);
    });
    connect(m_assembler, &TurnAssembler::questionReady, this, [this](const QString &q) {
        appendLog(QStringLiteral("[提问] %1").arg(q), QStringLiteral("#c9b6ff"));
        if (m_session)
            m_session->log(QStringLiteral("question"), {{QStringLiteral("text"), q}});
        m_ai->ask(q, m_memory ? m_memory->contextForQuestion(q) : QString());
        setStatus(QStringLiteral("AI 回答中…"), QStringLiteral("#7c5cff"));
    });
    connect(m_asrCandidate, &AsrBackend::textRecognized, this, [this](const QString &text) {
        appendLog(QStringLiteral("[你] %1").arg(text), QStringLiteral("#ffd479"));
        if (m_session)
            m_session->log(QStringLiteral("candidate_answer"), {{QStringLiteral("text"), text}});
    });
    connect(m_asrCandidate, &AsrBackend::errorOccurred, this, [this](const QString &err) {
        appendLog(QStringLiteral("[麦克风错误] %1").arg(err), QStringLiteral("#ff6b6b"));
        if (m_session)
            m_session->log(QStringLiteral("error"),
                           {{QStringLiteral("text"), QStringLiteral("[候选人ASR] ") + err}});
        if (m_asrCandidate)
            m_asrCandidate->stop();
    });
    connect(m_asrCandidate, &AsrBackend::infoMessage, this, [this](const QString &msg) {
        appendLog(QStringLiteral("[麦克风] %1").arg(msg), QStringLiteral("#8b8b9e"));
        if (m_session)
            m_session->log(QStringLiteral("info"),
                           {{QStringLiteral("text"), QStringLiteral("[候选人ASR] ") + msg}});
    });
    connect(m_asr, &AsrBackend::errorOccurred, this, [this](const QString &err) {
        appendLog(QStringLiteral("[错误] %1").arg(err), QStringLiteral("#ff6b6b"));
        if (m_session)
            m_session->log(QStringLiteral("error"),
                           {{QStringLiteral("text"), QStringLiteral("[面试官ASR] ") + err}});
        setStatus(QStringLiteral("错误"), QStringLiteral("#ff6b6b"));
        if (m_listening) {
            m_listening = false;
            m_btn->setText(QStringLiteral("开始面试"));
        }
        if (m_asrCandidate)
            m_asrCandidate->stop();
        if (m_asr)
            m_asr->stop();
        stopSession();
    });
    connect(m_asr, &AsrBackend::infoMessage, this, [this](const QString &msg) {
        appendLog(QStringLiteral("[连接] %1").arg(msg), QStringLiteral("#8b8b9e"));
        if (m_session)
            m_session->log(QStringLiteral("info"),
                           {{QStringLiteral("text"), QStringLiteral("[面试官ASR] ") + msg}});
        if (m_listening) {
            if (msg.contains(QStringLiteral("后重连")))
                setStatus(QStringLiteral("重连中…"), QStringLiteral("#ffb86b"));
            else if (msg.contains(QStringLiteral("已重连")))
                setStatus(QStringLiteral("面试中…"), QStringLiteral("#5ad469"));
        }
    });
    connect(m_ai, &AIClient::answered, this, [this](const QString &reply) {
        appendLog(QStringLiteral("[AI] %1").arg(reply), QStringLiteral("#a6f6a6"));
        if (m_session) {
            m_session->log(QStringLiteral("answer"),
                           {{QStringLiteral("text"), reply},
                            {QStringLiteral("usage"), m_ai->lastUsage()}});
        }
        if (m_listening) {
            const int pending = m_ai->pendingCount();
            setStatus(pending > 0
                          ? QStringLiteral("回答中（排队 %1）").arg(pending)
                          : QStringLiteral("面试中…"),
                      QStringLiteral("#5ad469"));
        }
    });
    connect(m_ai, &AIClient::failed, this, [this](const QString &err) {
        appendLog(QStringLiteral("[AI 错误] %1").arg(err), QStringLiteral("#ff6b6b"));
        if (m_session)
            m_session->log(QStringLiteral("error"), {{QStringLiteral("text"), err}});
        if (m_listening)
            setStatus(QStringLiteral("面试中…"), QStringLiteral("#5ad469"));
    });
}

void MainWindow::buildUi()
{
    setStyleSheet(QStringLiteral(R"(
        #root {
            background-color: rgba(12, 12, 18, 70);
            border: 1px solid rgba(150, 150, 180, 38);
            border-radius: 16px;
        }
        QLabel#title { color: rgba(235, 235, 245, 210); font-size: 17px; font-weight: 600; }
        QLabel#subtitle { color: rgba(180, 180, 200, 115); font-size: 12px; }
        QPushButton#closeBtn {
            color: rgba(180, 180, 200, 120); background: transparent; border: none;
            font-size: 20px; font-weight: 500;
        }
        QPushButton#closeBtn:hover { color: #ff8080; background: rgba(255, 255, 255, 20); border-radius: 8px; }
        QPushButton#minBtn {
            color: rgba(180, 180, 200, 120); background: transparent; border: none;
            font-size: 18px; font-weight: 500;
        }
        QPushButton#minBtn:hover { color: rgba(235, 235, 245, 220); background: rgba(255, 255, 255, 20); border-radius: 8px; }
        QLabel#status { color: rgba(210, 210, 225, 175); font-size: 13px; }
        QPushButton#primary {
            color: rgba(255, 255, 255, 220);
            background: rgba(124, 92, 255, 100);
            border: 1px solid rgba(160, 140, 255, 70);
            border-radius: 10px; padding: 12px; font-size: 15px; font-weight: 600;
        }
        QPushButton#primary:hover { background: rgba(124, 92, 255, 140); }
        QPushButton#primary:pressed { background: rgba(124, 92, 255, 75); }
        QTextEdit#log {
            background: rgba(0, 0, 0, 45);
            border: 1px solid rgba(150, 150, 180, 30);
            border-radius: 10px;
            color: rgba(215, 215, 230, 190);
            font-size: 13px; padding: 8px;
        }
    )"));

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);

    auto *root = new QFrame(this);
    root->setObjectName(QStringLiteral("root"));
    outer->addWidget(root);

    auto *lay = new QVBoxLayout(root);
    lay->setContentsMargins(18, 16, 18, 18);
    lay->setSpacing(12);

    auto *header = new QHBoxLayout();
    auto *title = new QLabel(QStringLiteral("会议 AI 助手"), root);
    title->setObjectName(QStringLiteral("title"));
    m_minBtn = new QPushButton(QStringLiteral("\u2013"), root);
    m_minBtn->setObjectName(QStringLiteral("minBtn"));
    m_minBtn->setFixedSize(30, 30);
    m_minBtn->setCursor(Qt::PointingHandCursor);
    m_minBtn->setToolTip(QStringLiteral("最小化"));
    auto *closeBtn = new QPushButton(QStringLiteral("\u00d7"), root);
    closeBtn->setObjectName(QStringLiteral("closeBtn"));
    closeBtn->setFixedSize(30, 30);
    closeBtn->setCursor(Qt::PointingHandCursor);
    header->addWidget(title);
    header->addStretch();
    header->addWidget(m_minBtn);
    header->addWidget(closeBtn);
    lay->addLayout(header);

    connect(m_minBtn, &QPushButton::clicked, this, &MainWindow::toggleMinimize);
    connect(closeBtn, &QPushButton::clicked, this, &QWidget::close);

    m_subtitle = new QLabel(QStringLiteral("共享屏幕时对观众不可见 · 仅本机可见"), root);
    m_subtitle->setObjectName(QStringLiteral("subtitle"));
    lay->addWidget(m_subtitle);

    m_status = new QLabel(root);
    m_status->setObjectName(QStringLiteral("status"));
    m_status->setTextFormat(Qt::RichText);
    lay->addWidget(m_status);
    setStatus(QStringLiteral("就绪"), QStringLiteral("#8b8b9e"));

    m_btn = new QPushButton(QStringLiteral("开始面试"), root);
    m_btn->setObjectName(QStringLiteral("primary"));
    m_btn->setCursor(Qt::PointingHandCursor);
    lay->addWidget(m_btn);
    connect(m_btn, &QPushButton::clicked, this, &MainWindow::toggleListening);

    m_log = new QTextEdit(root);
    m_log->setObjectName(QStringLiteral("log"));
    m_log->setReadOnly(true);
    lay->addWidget(m_log, 1);
}

void MainWindow::toggleListening()
{
    if (!m_listening) {
        if (m_asr->start()) {
            m_listening = true;
            m_btn->setText(QStringLiteral("结束面试"));
            setStatus(QStringLiteral("面试中…"), QStringLiteral("#5ad469"));
            appendLog(QStringLiteral("[系统] 面试开始"), QStringLiteral("#8b8b9e"));
            m_ai->resetMemory();
            if (m_memory && m_memory->weakPointCount() > 0)
                appendLog(QStringLiteral("[系统] 已加载最近 %1 条面试弱项")
                              .arg(m_memory->weakPointCount()),
                          QStringLiteral("#8b8b9e"));
            if (m_asrCandidate && m_cfg.candidateAsr && !m_asrCandidate->start())
                appendLog(QStringLiteral("[系统] 候选人麦克风未启动（不影响面试官识别）"),
                          QStringLiteral("#ffb86b"));
            stopSession();
            m_session = new SessionLogger();
            m_session->start();
        }
    } else {
        m_asr->stop();
        if (m_asrCandidate)
            m_asrCandidate->stop();
        m_listening = false;
        m_btn->setText(QStringLiteral("开始面试"));
        setStatus(QStringLiteral("面试已结束"), QStringLiteral("#8b8b9e"));
        appendLog(QStringLiteral("[系统] 面试结束"), QStringLiteral("#8b8b9e"));
        stopSession();
    }
}

void MainWindow::stopSession()
{
    if (!m_session)
        return;
    const QString sessionPath = m_session->path();
    m_session->finish();
    delete m_session;
    m_session = nullptr;

    if (!sessionPath.isEmpty()) {
        EpisodeArchiver archiver(m_cfg);
        archiver.archive(sessionPath);
    }
}

void MainWindow::toggleMinimize()
{
    if (!m_collapsed) {
        m_expandedSize = size();
        m_subtitle->hide();
        m_status->hide();
        m_btn->hide();
        m_log->hide();
        m_collapsed = true;
        m_minBtn->setText(QStringLiteral("\u25A1"));
        m_minBtn->setToolTip(QStringLiteral("还原"));
        setFixedHeight(64);
    } else {
        m_subtitle->show();
        m_status->show();
        m_btn->show();
        m_log->show();
        m_collapsed = false;
        m_minBtn->setText(QStringLiteral("\u2013"));
        m_minBtn->setToolTip(QStringLiteral("最小化"));
        setMinimumHeight(0);
        setMaximumHeight(QWIDGETSIZE_MAX);
        resize(m_expandedSize);
    }
}

void MainWindow::appendLog(const QString &text, const QString &color)
{
    const QString safe = text.toHtmlEscaped();
    if (color.isEmpty())
        m_log->append(safe);
    else
        m_log->append(QStringLiteral("<span style='color:%1'>%2</span>").arg(color, safe));
}

void MainWindow::setStatus(const QString &text, const QString &color)
{
    m_status->setText(QStringLiteral("<span style='color:%1'>\u25cf</span> %2")
                          .arg(color, text.toHtmlEscaped()));
}

void MainWindow::applyUnshareable()
{
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    SetWindowDisplayAffinity(hwnd, 0x00000011);
#endif
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (m_listening) {
        m_asr->stop();
        if (m_asrCandidate)
            m_asrCandidate->stop();
        m_listening = false;
    }
    stopSession();
    QWidget::closeEvent(e);
}

void MainWindow::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    applyUnshareable();
    QTimer::singleShot(0, this, [this]() { applyUnshareable(); });
}

void MainWindow::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton)
        m_dragOffset = e->globalPosition().toPoint() - frameGeometry().topLeft();
    QWidget::mousePressEvent(e);
}

void MainWindow::mouseMoveEvent(QMouseEvent *e)
{
    if (e->buttons() & Qt::LeftButton)
        move(e->globalPosition().toPoint() - m_dragOffset);
    QWidget::mouseMoveEvent(e);
}
