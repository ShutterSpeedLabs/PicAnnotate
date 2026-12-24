#include "activity.h"

#include <QCoreApplication>
#include <QThread>

#include <algorithm>

Activity &Activity::instance()
{
    static Activity *all = [] {
        auto *made = new Activity;
        // The first to say something may be a thread that is gone soon.
        if (qApp)
            made->moveToThread(qApp->thread());
        return made;
    }();
    return *all;
}

void Activity::say(const QString &key, const QString &text)
{
    Activity *all = &instance();
    const auto take = [all, key, text] {
        const auto it = std::find_if(all->m_all.begin(), all->m_all.end(), [&key](const auto &one) { return one.first == key; });
        if (it == all->m_all.end()) {
            if (text.isEmpty())
                return;
            all->m_all.append({key, text});
        } else if (text.isEmpty()) {
            all->m_all.erase(it);
        } else if (it->second == text) {
            return;
        } else {
            it->second = text;
        }
        emit all->changed();
    };
    if (QThread::currentThread() == all->thread())
        take();
    else
        QMetaObject::invokeMethod(all, take, Qt::QueuedConnection);
}

QString Activity::text() const
{
    return m_all.isEmpty() ? QString() : m_all.last().second;
}
