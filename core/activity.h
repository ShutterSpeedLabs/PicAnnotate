#ifndef ACTIVITY_H
#define ACTIVITY_H

#include <QList>
#include <QObject>
#include <QPair>
#include <QString>

// What the AI models are doing now, in a few words, for the bar at the bottom of the window:
// "D-FINE, image 12 of 400". Whoever starts something long says so here and takes it back
// when it is over. For every thread.
class Activity : public QObject
{
    Q_OBJECT
public:
    static Activity &instance();

    // `key` is whose it is; an empty `text` takes it back.
    static void say(const QString &key, const QString &text);
    // The one that was begun last; empty when nothing is being done.
    QString text() const;

signals:
    void changed();

private:
    Activity() = default;
    QList<QPair<QString, QString>> m_all;
};

#endif // ACTIVITY_H
