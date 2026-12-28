#ifndef GRAPHICSCARDS_H
#define GRAPHICSCARDS_H

#include <QDate>
#include <QString>
#include <QVector>

struct GraphicsCard
{
    enum class Maker { Other, Nvidia, Intel, Amd, Apple };

    QString name;
    Maker maker = Maker::Other;
    QString driver;      // its version
    QDate driverDate;    // only where the system tells

    QString describe() const;
};

// The computer's graphics cards as the system lists them. Nothing here touches a
// card: some drivers freeze the screen when they are asked to compute.
namespace GraphicsCards {

const QVector<GraphicsCard> &list();
// Windows keeps an entry of a card for every driver that it ever had. Of the same card with
// several drivers only the newest is really there; two that are alike share one driver.
QVector<GraphicsCard> withoutOldDrivers(const QVector<GraphicsCard> &cards);
bool has(GraphicsCard::Maker maker);

// Changes when a card or its driver does, so that what was found out about the old
// one no longer counts.
QString fingerprint(const QVector<GraphicsCard> &cards);
QString fingerprint();

// Why trying these cards may freeze the screen; empty when nothing speaks against it.
QString risk(const QVector<GraphicsCard> &cards, const QDate &today);
QString risk();

} // namespace GraphicsCards

#endif // GRAPHICSCARDS_H
