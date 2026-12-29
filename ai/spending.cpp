#include "spending.h"

#include <QSettings>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace {
const char kLimit[] = "ai/services/limitDollars";
}

Spending &Spending::instance()
{
    static Spending spending;
    return spending;
}

double Spending::usualLimit()
{
    return std::clamp(QSettings().value(QLatin1String(kLimit), 2.0).toDouble(), 0.0, 10000.0);
}

void Spending::setUsualLimit(double dollars)
{
    QSettings().setValue(QLatin1String(kLimit), std::clamp(dollars, 0.0, 10000.0));
}

void Spending::begin(double limit, const QVector<ChatServer::Model> &models)
{
    stop();     // whoever still waited belonged to the run before
    m_models.clear();
    for (const ChatServer::Model &one : models)
        m_models.insert(one.id, one);
    m_spent = 0.0;
    m_limit = m_next = std::max(0.0, limit);
    m_unknown = 0;
    m_asked = m_stopped = false;
}

void Spending::add(const ChatServer::Answer &answer, const QString &model)
{
    double cost = answer.cost;
    if (cost < 0.0) {
        const ChatServer::Model known = m_models.value(model);
        if (known.pricePerToken >= 0.0 && known.pricePerTokenWritten >= 0.0 && answer.tokensRead + answer.tokensWritten > 0)
            cost = answer.tokensRead * known.pricePerToken + answer.tokensWritten * known.pricePerTokenWritten;
    }
    if (cost < 0.0) {
        ++m_unknown;
        return;
    }
    m_spent += cost;
    emit changed(m_spent);
    if (m_limit <= 0.0 || m_spent < m_next || m_asked || m_stopped)
        return;
    m_asked = true;
    // Later: whoever gets the answer is still in the middle of it.
    QTimer::singleShot(0, this, [this] {
        if (m_asked)
            emit reached(m_spent, m_limit);
    });
}

QString Spending::said() const
{
    return tr("It stopped at %1 US dollars, your limit. What was done until then is kept.").arg(m_spent, 0, 'f', 2);
}

void Spending::wait(QObject *asker, const std::function<void()> &later, const std::function<void(const QString &)> &never)
{
    if (m_stopped) {
        QTimer::singleShot(0, asker, [never, why = said()] { never(why); });
        return;
    }
    m_waiting.append({asker, later, never});
}

void Spending::goOn()
{
    if (!m_asked)
        return;
    m_asked = false;
    // A single answer can have cost more than the limit.
    m_next = m_spent + m_limit;
    const QVector<Waiting> waiting = std::exchange(m_waiting, {});
    for (const Waiting &one : waiting) {
        if (one.asker)
            one.later();
    }
}

void Spending::stop()
{
    if (m_asked)
        m_stopped = true;
    m_asked = false;
    const QString why = said();
    const QVector<Waiting> waiting = std::exchange(m_waiting, {});
    for (const Waiting &one : waiting) {
        if (one.asker)
            one.never(why);
    }
}
