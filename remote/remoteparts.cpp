#include "remoteparts.h"

#include "helperparts.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QSettings>

#include <algorithm>

namespace {

QString tr(const char *text) { return QCoreApplication::translate("RemoteParts", text); }

QString keyFor(const QString &computerId) { return QStringLiteral("remote/partsShown/") + computerId; }

} // namespace

QVector<RemoteParts::Part> RemoteParts::from(const QJsonObject &answer)
{
    const QJsonObject all = answer[QStringLiteral("parts")].toObject();
    const bool online = answer[QStringLiteral("online")].toBool();
    const auto stateOf = [&all](const char *id) { return all[QLatin1String(id)][QStringLiteral("state")].toString(); };
    QVector<Part> parts;

    if (const QJsonObject one = all[QStringLiteral("driver")].toObject(); !one.isEmpty()) {
        Part part;
        part.id = QStringLiteral("driver");
        part.name = tr("NVIDIA's driver");
        const double version = one[QStringLiteral("version")].toDouble(), least = one[QStringLiteral("least")].toDouble();
        const QString state = stateOf("driver");
        part.there = state == QLatin1String("there");
        part.state = part.there ? tr("there, %1").arg(version, 0, 'f', 2) : state == QLatin1String("old") ? tr("too old: %1, needed is %2").arg(version, 0, 'f', 2).arg(least, 0, 'f', 0) : tr("missing");
        const bool ubuntu = one[QStringLiteral("way")].toString() == QLatin1String("ubuntu");
        if (!part.there)
            part.way = !ubuntu ? Part::Way::Page : online ? Part::Way::Terminal : Part::Way::Not;
        part.about = part.there ? tr("Makes the graphics card usable.")
                     : !ubuntu  ? tr("Get it at that computer from nvidia.com/drivers, and restart it.")
                     : online   ? tr("Ubuntu installs the one that fits. Asks for your password in a terminal; the computer has to be restarted after it.")
                                : tr("Ubuntu fetches it from its own servers, and that computer has no internet now.");
        part.bytes = part.there ? 0 : 5e8;
        part.advised = part.way == Part::Way::Terminal;
        parts << part;
    }
    if (const QJsonObject one = all[QStringLiteral("cuda")].toObject(); !one.isEmpty()) {
        Part part;
        part.id = QStringLiteral("cuda");
        part.name = tr("CUDA for the graphics card");
        const QString state = stateOf("cuda");
        part.there = state == QLatin1String("there");
        part.state = part.there ? tr("there") : state == QLatin1String("waits") ? tr("needs the driver first") : tr("missing");
        part.way = state == QLatin1String("missing") ? Part::Way::Here : Part::Way::Not;
        part.about = tr("AI models of PicAnnotate run much faster with it. NVIDIA's libraries from pypi.org, under NVIDIA's own licence.");
        // NVIDIA's own is there, but not what ONNX Runtime needs beside it.
        if (const QString installed = one[QStringLiteral("installed")].toString(); !installed.isEmpty() && !part.there) {
            const bool whole = one[QStringLiteral("whole")].toBool();
            if (state == QLatin1String("missing"))
                part.state = whole ? tr("CUDA %1 is there, but does not work with PicAnnotate").arg(installed) : tr("CUDA %1 is there, two parts are missing").arg(installed);
            part.about = whole ? tr("PicAnnotate's models did not run with the CUDA in %1. This fetches a set of its own from github.com and pypi.org; yours stays as it is.").arg(one[QStringLiteral("folder")].toString())
                               : tr("Uses your CUDA in %1. NVIDIA's installer does not bring ONNX Runtime's part for it, nor cuDNN: only these are fetched, from github.com and pypi.org.").arg(one[QStringLiteral("folder")].toString());
        }
        part.bytes = one[QStringLiteral("bytes")].toDouble();
        part.advised = part.way == Part::Way::Here;
        parts << part;
    }
    for (const char *id : {"detectors", "language"}) {
        const QJsonObject one = all[QLatin1String(id)].toObject();
        if (one.isEmpty())
            continue;
        const bool detectors = id[0] == 'd';
        Part part;
        part.id = QLatin1String(id);
        part.name = detectors ? tr("Python and PyTorch, to train detectors") : tr("Python and PyTorch, to train vision-language models");
        const QString state = stateOf(id), version = one[QStringLiteral("version")].toString(), card = one[QStringLiteral("card")].toString();
        part.there = state == QLatin1String("there");
        part.again = state == QLatin1String("slow");
        part.state = part.again ? tr("there, but it does not use the graphics card") : !part.there ? tr("missing") : card.isEmpty() ? tr("there, PyTorch %1, on the processor").arg(version) : tr("there, PyTorch %1, on the graphics card").arg(version);
        part.way = part.there ? Part::Way::Not : Part::Way::Here;
        part.about = detectors ? tr("Detectors, keypoints, turned boxes and classes of images. From pypi.org and pytorch.org.") : tr("PaliGemma, Gemma 4, Qwen, InternVL and Florence-2. From pypi.org and pytorch.org.");
        if (!one[QStringLiteral("python")].toBool() && !part.there)
            part.about += QLatin1Char(' ') + tr("That computer has no Python that is new enough; one is fetched with it, into your account only.");
        if (one[QStringLiteral("chosen")].toBool()) {
            // Their own environment is changed in the list of Pythons, which first says what would change.
            QStringList lacks;
            for (const QJsonValue &each : one[QStringLiteral("lacks")].toArray())
                lacks << each.toString();
            part.again = false;
            part.way = Part::Way::Not;
            if (!lacks.isEmpty())
                part.state = tr("the chosen one lacks %1").arg(lacks.join(QStringLiteral(", ")));
            part.about = tr("Chosen: %1.").arg(one[QStringLiteral("path")].toString()) + (part.there ? QString() : QLatin1Char(' ') + tr("Press Choose Python to install what it lacks, or to take another one."));
        } else if (!part.there) {
            part.about += QLatin1Char(' ') + tr("If there is one already, press Choose Python.");
        }
        part.bytes = part.way == Part::Way::Not ? 0 : one[QStringLiteral("bytes")].toDouble();
        parts << part;
    }
    if (const QJsonObject one = all[QStringLiteral("ollama")].toObject(); !one.isEmpty()) {
        Part part;
        part.id = QStringLiteral("ollama");
        part.name = tr("Ollama, for drafts");
        const QString state = stateOf("ollama");
        const bool terminal = one[QStringLiteral("way")].toString() == QLatin1String("terminal"), stopped = state == QLatin1String("stopped");
        part.there = state == QLatin1String("there");
        part.state = part.there ? tr("there, %1").arg(one[QStringLiteral("version")].toString()) : stopped ? tr("there, but it does not run") : tr("missing");
        part.way = part.there ? Part::Way::Not : terminal ? Part::Way::Terminal : Part::Way::Here;
        part.about = tr("AI models that write captions, questions and answers, on that computer only. From ollama.com.");
        if (part.way == Part::Way::Terminal)
            part.about += QLatin1Char(' ') + tr("Asks for your password in a terminal.");
        part.bytes = stopped ? 0 : one[QStringLiteral("bytes")].toDouble();
        parts << part;
    }
    if (const QJsonObject one = all[QStringLiteral("model")].toObject(); !one.isEmpty()) {
        Part part;
        part.id = QStringLiteral("model");
        const QString name = one[QStringLiteral("name")].toString();
        const double gb = answer[QStringLiteral("card_gb")].toDouble();
        QStringList models;
        for (const QJsonValue &model : one[QStringLiteral("models")].toArray())
            models << model.toString();
        part.there = !models.isEmpty();
        part.name = part.there ? tr("A model for Ollama") : tr("A model for Ollama: %1").arg(name);
        if (models.size() > 3)
            models = models.mid(0, 3) << QStringLiteral("...");
        part.state = part.there ? tr("there: %1").arg(models.join(QStringLiteral(", "))) : tr("missing");
        // Ollama itself fetches it, and it cannot be told the way through here from outside.
        part.way = part.there || !online ? Part::Way::Not : Part::Way::Here;
        part.about = !part.there && !online ? tr("Ollama fetches it itself, and that computer has no internet now.")
                     : gb > 0               ? tr("It sees images, and is the best that fits the %1 GB of the graphics card.").arg(gb, 0, 'f', 0)
                                            : tr("It sees images, and is small enough for the processor; that is slow.");
        part.bytes = one[QStringLiteral("bytes")].toDouble();
        parts << part;
    }
    return parts;
}

QStringList RemoteParts::open(const QVector<Part> &parts)
{
    QStringList ids;
    for (const Part &part : parts) {
        if (!part.there && part.way != Part::Way::Not)
            ids << (part.again ? part.id + QStringLiteral("-again") : part.id);
    }
    return ids;
}

QString RemoteParts::command(const QStringList &ids, const QString &model, int port)
{
    // Goes through the shells of three systems: no quotes, nothing that one of them reads anew.
    QStringList steps;
    if (ids.contains(QLatin1String("ollama"))) {
        QString one = QStringLiteral("for p in curl zstd; do command -v $p >/dev/null || sudo apt-get install -y $p; done; curl -fsSL https://ollama.com/install.sh | sh");
        if (port > 0)
            one = QStringLiteral("export HTTPS_PROXY=http://127.0.0.1:%1; ").arg(port) + one;
        steps << one;
        // The other computer has said the name, and this becomes a command on this one.
        if (ids.contains(QLatin1String("model")) && port == 0 && HelperParts::isModelName(model)) {
            // Its server has just been started and needs a moment. After half a minute "pull" says what is wrong.
            steps << QStringLiteral("(for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do ollama list >/dev/null 2>&1 && break; sleep 2; done)")
                  << QStringLiteral("ollama pull %1").arg(model);
        }
    }
    // Last: it ends with a restart.
    if (ids.contains(QLatin1String("driver")))
        steps << QStringLiteral("(command -v ubuntu-drivers >/dev/null || sudo apt-get install -y ubuntu-drivers-common) && sudo ubuntu-drivers install && echo && echo Restart that computer now, so that the driver is used.");
    // Whatever shell the person has chosen there, these are words for the usual one.
    return steps.isEmpty() ? QString() : QStringLiteral("sh -c '%1'").arg(steps.join(QStringLiteral(" && ")));
}

bool RemoteParts::isNews(const QString &computerId, const QVector<Part> &parts)
{
    const QStringList shown = QSettings().value(keyFor(computerId)).toStringList(), now = open(parts);
    return std::any_of(now.cbegin(), now.cend(), [&shown](const QString &id) { return !shown.contains(id); });
}

void RemoteParts::setShown(const QString &computerId, const QVector<Part> &parts)
{
    // What was installed meanwhile and goes missing later is news again.
    QSettings().setValue(keyFor(computerId), open(parts));
}
