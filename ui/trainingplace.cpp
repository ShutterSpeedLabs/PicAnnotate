#include "trainingplace.h"

#include "pythondialog.h"

#include "../ai/trainrun.h"
#include "../remote/workplace.h"

#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>

TrainingPlace::TrainingPlace(QLineEdit *field, QPushButton *choose, QPushButton *make, QLabel *state, bool detectors, QObject *parent)
    : QObject(parent)
    , m_field(field)
    , m_choose(choose)
    , m_make(make)
    , m_state(state)
    , m_timer(new QTimer(this))
    , m_detectors(detectors)
{
    m_make->setText(tr("Make It There..."));
    m_make->setObjectName(QStringLiteral("makePython"));
    m_timer->setInterval(2000);
    connect(m_make, &QPushButton::clicked, this, &TrainingPlace::make);
    connect(m_timer, &QTimer::timeout, this, &TrainingPlace::look);
    connect(&WorkPlace::instance(), &WorkPlace::changed, this, [this] {
        show();
        emit changed();
    });
    show();
}

QString TrainingPlace::python() const
{
    return WorkPlace::isAway() ? TrainRun::findPython(m_detectors) : m_field->text().trimmed();
}

void TrainingPlace::show()
{
    const bool away = WorkPlace::isAway();
    m_field->setEnabled(!away);
    m_field->setText(away ? tr("the one on %1").arg(WorkPlace::instance().name()) : TrainRun::findPython(m_detectors));
    m_make->hide();
    m_timer->stop();
    m_job.clear();
}

void TrainingPlace::choose(QWidget *window)
{
    PythonDialog dialog(WorkPlace::isAway() ? WorkPlace::computerId() : QString(), m_detectors, window);
    dialog.exec();
    if (!dialog.hasChanged())
        return;
    if (!WorkPlace::isAway())
        m_field->setText(TrainRun::localPython(m_detectors));
    emit changed();
}

bool TrainingPlace::isLacking(const QString &path, const QString &system)
{
    const bool lacking = WorkPlace::isAway() && path.isEmpty();
    m_make->setVisible(lacking && !system.isEmpty() && m_job.isEmpty());
    if (lacking && m_job.isEmpty()) {
        const QString name = WorkPlace::instance().name();
        m_state->setText(system.isEmpty() ? tr("%1 has no Python. Install Python 3.12 there (on Windows from python.org), then open this window again.").arg(name)
                                          : tr("%1 has no Python for this yet. Choose one that is there, or PicAnnotate makes one there: about 8 GB, once.").arg(name));
    }
    return lacking;
}

void TrainingPlace::make()
{
    const QString name = WorkPlace::instance().name();
    const QString folder = m_detectors ? QStringLiteral("picannotate/detector-env") : QStringLiteral("picannotate/training-env");
    if (QMessageBox::question(m_make->window(), tr("Python for Training"),
                              tr("%1 makes itself a Python for training in the folder %2 of your account there. It downloads PyTorch for its graphics card from pytorch.org and %3 from pypi.org, "
                                 "up to 8 GB. That goes on when this window is closed. Go on?").arg(name, folder, m_detectors ? QStringLiteral("RF-DETR") : tr("Hugging Face's libraries")))
        != QMessageBox::Yes)
        return;
    m_computer = WorkPlace::computerId();
    RemoteLink *link = WorkPlace::linkTo(m_computer);
    if (!link)
        return;
    m_make->hide();
    m_read = 0;
    m_step = 0;
    m_state->setText(tr("Beginning there ..."));
    link->ask({{"op", "train.environment"}, {"detectors", m_detectors}}, {}, this, [this](const RemoteAnswer &answer) {
        if (!answer.ok) {
            m_state->setText(answer.error);
            m_make->show();
            return;
        }
        m_job = answer.data[QStringLiteral("job")].toString();
        m_timer->start();
    });
}

void TrainingPlace::look()
{
    RemoteLink *link = WorkPlace::linkTo(m_computer);
    if (!link || m_job.isEmpty())
        return;
    m_timer->stop();
    link->ask({{"op", "train.look"}, {"job", m_job}, {"log", m_read}}, {}, this, [this](const RemoteAnswer &answer) {
        if (m_job.isEmpty())
            return;
        if (!answer.ok) {
            m_state->setText(answer.error);
            m_timer->start(8000);
            return;
        }
        const QByteArray log = answer.parts.value(0);
        const QString errors = QString::fromUtf8(answer.parts.value(1));
        m_read += log.size();
        bool done = false;
        for (const QByteArray &line : log.split('\n')) {
            if (!line.startsWith("@@"))
                continue;
            const QJsonObject said = QJsonDocument::fromJson(line.mid(2).trimmed()).object();
            done = done || said[QStringLiteral("event")].toString() == QLatin1String("done");
            m_step = std::max(m_step, said[QStringLiteral("step")].toInt());
        }
        if (answer.data[QStringLiteral("running")].toBool() || m_read < answer.data[QStringLiteral("log_size")].toInteger()) {
            const QString last = errors.trimmed().section(QLatin1Char('\n'), -1).trimmed().left(110);
            m_state->setText(tr("Making the Python there, step %1 of 4. %2").arg(std::min(4, m_step + 1)).arg(last));
            m_timer->start(2000);
            return;
        }
        m_job.clear();
        if (done)
            emit changed();
        else {
            m_state->setText(TrainRun::explain(errors + QLatin1Char('\n') + QString::fromUtf8(log)));
            m_make->show();
        }
    });
}
