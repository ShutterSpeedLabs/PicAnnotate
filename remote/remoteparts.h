#ifndef REMOTEPARTS_H
#define REMOTEPARTS_H

#include "remotecomputer.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

// What another computer has and lacks, from what its helper says (see HelperParts), in words
// and with what can be done about it.
namespace RemoteParts {

struct Part
{
    // Here: by the helper; Terminal: the person types a password; Page: on NVIDIA's page, at
    // that computer; Not: now, or at all.
    enum class Way { Not, Here, Terminal, Page };

    QString id;              // "driver", "cuda", "detectors", "language", "ollama", "model"
    QString name, state;     // "CUDA for the graphics card", "missing"
    QString about;           // what it is good for, and where it comes from
    bool there = false;
    Way way = Way::Not;
    double bytes = 0;        // to download
    bool advised = false;    // ticked at first
    bool again = false;      // one is there, but not the right one
};

QVector<Part> from(const QJsonObject &answer);
// Those that can be installed now, in the words that remember what was offered before.
QStringList open(const QVector<Part> &parts);
// What a terminal there has to run for these parts, in the order that they need. `port`: of
// the way to the internet through here, 0 for none.
QString command(const QStringList &ids, const QString &model, int port);

// Whether the list is to open by itself: something is missing that it has not shown yet.
bool isNews(const QString &computerId, const QVector<Part> &parts);
void setShown(const QString &computerId, const QVector<Part> &parts);

} // namespace RemoteParts

#endif // REMOTEPARTS_H
