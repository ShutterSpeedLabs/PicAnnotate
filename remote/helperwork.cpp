#include "helperwork.h"

#include "remotework.h"

#include "../core/project.h"
#include "../io/datasetformat.h"
#include "../io/datasetrecipe.h"
#include "../io/imagelikeness.h"
#include "../io/qualitycheck.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QThread>
#include <QUuid>

HelperWork::HelperWork(RemoteHelper *helper)
    : QObject(helper)
    , m_helper(helper)
{
    m_pool.setMaxThreadCount(std::max(4, QThread::idealThreadCount()));
    m_long.setMaxThreadCount(1);
    helper->handle(QStringLiteral("image.measure"), [this](const HelperCallPtr &call) {
        m_pool.start([call] { call->answer({}, {QualityCheck::packed(QualityCheck::measureFile(call->text("path")))}); });
    });
    helper->handle(QStringLiteral("image.like"), [this](const HelperCallPtr &call) {
        m_pool.start([call] {
            QualityCheck::Measures only;
            only.like = ImageLikeness::ofFile(call->text("path"));
            call->answer({}, {QualityCheck::packed(only)});
        });
    });
    helper->handle(QStringLiteral("export.prepare"), [this](const HelperCallPtr &call) { prepareExport(call); });
    helper->handle(QStringLiteral("work.stop"), [this](const HelperCallPtr &call) {
        if (const auto stop = m_stops.value(call->text("work")))
            *stop = true;
    });
    // Exports that a window did not fetch the end of.
    const QDateTime old = QDateTime::currentDateTime().addDays(-1);
    for (const QFileInfo &one : QDir(exportsFolder()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (one.lastModified() < old)
            QDir(one.absoluteFilePath()).removeRecursively();
    }
}

HelperWork::~HelperWork()
{
    for (const auto &stop : std::as_const(m_stops))
        *stop = true;
    m_pool.clear();
    m_long.clear();
    m_pool.waitForDone(10000);
    m_long.waitForDone(10000);
}

QString HelperWork::exportsFolder()
{
    return RemoteHelper::folder() + QStringLiteral("/exports");
}

void HelperWork::prepareExport(const HelperCallPtr &call)
{
    const QString work = call->text("work");
    const auto stop = std::make_shared<std::atomic_bool>(false);
    m_stops.insert(work, stop);
    m_helper->setBusy(QStringLiteral("export ") + work, true);
    const QPointer<QObject> session(call->session());
    m_long.start([this, call, work, stop, session] {
        const auto finish = [this, work] {
            QMetaObject::invokeMethod(this, [this, work] {
                m_stops.remove(work);
                m_helper->setBusy(QStringLiteral("export ") + work, false);
            }, Qt::QueuedConnection);
        };
        const QString folder = exportsFolder() + QLatin1Char('/') + QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto refuse = [&](const QString &why) {
            QDir(folder).removeRecursively();
            call->refuse(QStringLiteral("export"), why);
            finish();
        };
        // The project as the window has it, with everything that is not saved yet.
        QDir().mkpath(folder);
        QFile file(folder + QStringLiteral("/project.json"));
        const QByteArray json = qUncompress(call->part(0));
        if (json.isEmpty() || !file.open(QIODevice::WriteOnly) || file.write(json) != json.size()) {
            refuse(RemoteHelper::tr("Could not write there. Is the disk full?"));
            return;
        }
        file.close();
        Project project;
        const ProjectLoadResult loaded = project.loadProject(file.fileName());
        if (!loaded.ok) {
            refuse(loaded.error);
            return;
        }
        ExportOptions options = RemoteWork::optionsFrom(call->head()[QStringLiteral("options")].toObject());
        qint64 told = 0;
        options.progress = [&](int done, int total) {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            if (now - told > 200) {
                told = now;
                QMetaObject::invokeMethod(this, [this, session, work, done, total] {
                    if (session)
                        m_helper->tell(session, {{"event", "work"}, {"work", work}, {"done", done}, {"total", total}});
                }, Qt::QueuedConnection);
            }
            return !stop->load();
        };
        Project changed;
        const DatasetTransform::Result made = DatasetTransform::prepare(project, options, DatasetRecipe::fromJson(call->head()[QStringLiteral("recipe")].toObject()), folder + QStringLiteral("/images"), &changed);
        QString error = made.error;
        const QString path = folder + QStringLiteral("/changed.json");
        if (!made.ok || !changed.save(path, &error)) {
            refuse(stop->load() ? QString() : error);
            return;
        }
        call->answer({{"folder", folder}, {"project", path}, {"result", RemoteWork::fromResult(made)}});
        finish();
    });
}
