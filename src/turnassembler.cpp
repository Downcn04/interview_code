#include "turnassembler.h"

#include <QStringList>

TurnAssembler::TurnAssembler(int fastMs, int normalMs, int maxWaitMs, QObject *parent)
    : QObject(parent)
    , m_fastMs(fastMs)
    , m_normalMs(normalMs)
    , m_maxWaitMs(maxWaitMs)
{
    m_fast.setSingleShot(true);
    m_normal.setSingleShot(true);
    m_maxWait.setSingleShot(true);
    connect(&m_fast, &QTimer::timeout, this, &TurnAssembler::onFast);
    connect(&m_normal, &QTimer::timeout, this, &TurnAssembler::onNormal);
    connect(&m_maxWait, &QTimer::timeout, this, &TurnAssembler::emitAndClear);
}

void TurnAssembler::push(const QString &finalText)
{
    const QString t = finalText.trimmed();
    if (t.isEmpty())
        return;

    if (m_buffer.isEmpty()) {
        m_buffer = t;
        if (m_maxWaitMs > 0)
            m_maxWait.start(m_maxWaitMs);
    } else {
        m_buffer += QStringLiteral("，") + t;
    }

    if (m_fastMs > 0)
        m_fast.start(m_fastMs);
    else
        onFast();

    if (m_normalMs > 0)
        m_normal.start(m_normalMs);
    else
        onNormal();
}

void TurnAssembler::flush()
{
    emitAndClear();
}

bool TurnAssembler::looksComplete(const QString &text) const
{
    const QString t = text.trimmed();
    if (t.size() < 3)
        return false;

    static const QStringList markers = {
        QStringLiteral("？"), QStringLiteral("?"), QStringLiteral("吗"),
        QStringLiteral("呢"), QStringLiteral("怎么"), QStringLiteral("为什么"),
        QStringLiteral("如何"), QStringLiteral("什么"), QStringLiteral("能不能"),
        QStringLiteral("请"), QStringLiteral("说说"), QStringLiteral("介绍"),
        QStringLiteral("区别"), QStringLiteral("实现"), QStringLiteral("优化"),
        QStringLiteral("设计"), QStringLiteral("排查"),
    };
    for (const QString &m : markers) {
        if (t.contains(m))
            return true;
    }
    return t.size() >= 20;
}

void TurnAssembler::onFast()
{
    if (looksComplete(m_buffer))
        emitAndClear();
}

void TurnAssembler::onNormal()
{
    emitAndClear();
}

void TurnAssembler::emitAndClear()
{
    m_fast.stop();
    m_normal.stop();
    m_maxWait.stop();

    const QString text = m_buffer.trimmed();
    m_buffer.clear();
    if (!text.isEmpty())
        emit questionReady(text);
}
