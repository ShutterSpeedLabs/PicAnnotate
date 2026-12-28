#include "pythondialog.h"

#include "theme.h"

#include "../ai/pythondesk.h"
#include "../remote/remotecomputer.h"
#include "../remote/workplace.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

std::function<bool(const QString &)> PythonDialog::s_answer;
std::function<QString()> PythonDialog::s_path;

namespace {

QStringList texts(const QJsonValue &value)
{
    QStringList all;
    for (const QJsonValue &one : value.toArray())
        all << one.toString();
    return all;
}

} // namespace

PythonDialog::PythonDialog(const QString &computerId, bool forDetectors, QWidget *parent)
    : QDialog(parent)
    , m_computer(computerId)
    , m_name(computerId.isEmpty() ? tr("this computer") : RemoteComputers::byId(computerId).name)
    , m_kind(new QComboBox(this))
    , m_list(new QTreeWidget(this))
    , m_all(new QCheckBox(tr("Also those inside other programs"), this))
    , m_about(new QLabel(this))
    , m_state(new QLabel(this))
    , m_search(new QPushButton(tr("Search All Drives"), this))
    , m_path(new QPushButton(tr("By Path..."), this))
    , m_install(new QPushButton(tr("Install What It Lacks..."), this))
    , m_use(new QPushButton(tr("Use This One"), this))
    , m_timer(new QTimer(this))
{
    setObjectName(QStringLiteral("pythonDialog"));
    setWindowTitle(computerId.isEmpty() ? tr("Python for Training") : tr("Python for Training on %1").arg(m_name));
    m_list->setObjectName(QStringLiteral("pythonList"));
    m_all->setObjectName(QStringLiteral("pythonAll"));
    m_search->setObjectName(QStringLiteral("pythonSearch"));
    m_install->setObjectName(QStringLiteral("pythonInstall"));
    m_use->setObjectName(QStringLiteral("pythonUse"));
    m_state->setObjectName(QStringLiteral("pythonState"));
    m_kind->setObjectName(QStringLiteral("pythonKind"));
    m_kind->addItems({tr("Detectors, keypoints and classes of images"), tr("Vision-language models")});
    m_kind->setCurrentIndex(forDetectors ? 0 : 1);
    m_all->setToolTip(tr("Blender and others bring a Python of their own. Installing into one of these can break that program."));
    m_search->setToolTip(tr("Goes through every folder of all fixed drives, which takes some minutes. What it finds is remembered."));
    m_list->setHeaderLabels({tr("Folder"), tr("Made by"), tr("Python"), tr("PyTorch"), tr("Lacks")});
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->header()->setStretchLastSection(true);
    for (QLabel *label : {m_about, m_state})
        label->setWordWrap(true);
    m_about->setMinimumHeight(2 * m_about->fontMetrics().lineSpacing());
    m_about->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_state->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *close = new QPushButton(tr("Close"), this);

    auto *top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("To train:"), this));
    top->addWidget(m_kind);
    top->addStretch();
    top->addWidget(m_all);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_search);
    buttons->addWidget(m_path);
    buttons->addStretch();
    buttons->addWidget(m_install);
    buttons->addWidget(m_use);
    buttons->addWidget(close);
    auto *all = new QVBoxLayout(this);
    all->addLayout(top);
    all->addWidget(m_list, 1);
    all->addWidget(m_about);
    all->addWidget(m_state);
    all->addLayout(buttons);
    for (QPushButton *button : {m_search, m_path, m_install, close})
        button->setAutoDefault(false);
    m_use->setDefault(true);
    resize(900, 440);

    connect(m_kind, &QComboBox::currentIndexChanged, this, &PythonDialog::fill);
    connect(m_all, &QCheckBox::toggled, this, &PythonDialog::fill);
    connect(m_list, &QTreeWidget::currentItemChanged, this, &PythonDialog::showChosen);
    connect(m_list, &QTreeWidget::itemDoubleClicked, this, &PythonDialog::use);
    connect(m_search, &QPushButton::clicked, this, [this] {
        const bool busy = m_answer[QStringLiteral("searching")].toBool() || m_answer[QStringLiteral("installing")][QStringLiteral("running")].toBool();
        ask({{"op", busy ? "python.stop" : "python.search"}}, [this](const QJsonObject &, const QString &error) {
            if (!error.isEmpty())
                say(error, false);
            look();
        });
    });
    connect(m_path, &QPushButton::clicked, this, &PythonDialog::byPath);
    connect(m_install, &QPushButton::clicked, this, &PythonDialog::install);
    connect(m_use, &QPushButton::clicked, this, &PythonDialog::use);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    m_timer->setSingleShot(true);
    m_timer->setInterval(1000);
    connect(m_timer, &QTimer::timeout, this, &PythonDialog::look);
    say(tr("Looking at %1 ...").arg(m_name));
    showChosen();
    QTimer::singleShot(0, this, &PythonDialog::look);
    Theme::applyWindowChrome(this);
}

void PythonDialog::ask(const QJsonObject &question, const std::function<void(const QJsonObject &, const QString &)> &done, int ms)
{
    if (m_computer.isEmpty()) {
        PythonDesk::instance().answer(question, this, done);
        return;
    }
    RemoteLink *link = WorkPlace::linkTo(m_computer);
    if (!link) {
        done({}, tr("The other computer is not in the list any more."));
        return;
    }
    link->ask(question, {}, this, [done](const RemoteAnswer &answer) { done(answer.data, answer.ok ? QString() : answer.error); }, ms);
}

bool PythonDialog::detectors() const { return m_kind->currentIndex() == 0; }
QString PythonDialog::part() const { return detectors() ? QStringLiteral("detectors") : QStringLiteral("language"); }

void PythonDialog::say(const QString &text, bool good)
{
    m_state->setStyleSheet(good ? QString() : QStringLiteral("color: #f0b95a;"));
    m_state->setText(text);
    m_state->setVisible(!text.isEmpty());
}

void PythonDialog::look()
{
    if (std::exchange(m_waiting, true))
        return;
    ask({{"op", "python.list"}}, [this](const QJsonObject &answer, const QString &error) {
        m_waiting = false;
        if (!error.isEmpty()) {
            say(error, false);
            return;
        }
        const bool same = answer[QStringLiteral("found")] == m_answer[QStringLiteral("found")] && answer[QStringLiteral("used")] == m_answer[QStringLiteral("used")];
        m_answer = answer;
        const QJsonObject installing = answer[QStringLiteral("installing")].toObject();
        const bool isSearching = answer[QStringLiteral("searching")].toBool(), isInstalling = installing[QStringLiteral("running")].toBool();
        // The list must not jump under the mouse while something goes on.
        if (!same)
            fill();
        if (isInstalling) {
            const QString text = installing[QStringLiteral("text")].toString();
            say(tr("Installing into %1 ...").arg(QDir::toNativeSeparators(installing[QStringLiteral("path")].toString())) + QLatin1Char('\n') + text);
        } else if (isSearching) {
            say(tr("Searching all drives of %1: %2").arg(m_name, QDir::toNativeSeparators(answer[QStringLiteral("at")].toString())));
        } else if (m_wasInstalling) {
            m_changed = true;
            const bool ok = installing[QStringLiteral("ok")].toBool();
            const QString before = installing[QStringLiteral("before")].toString();
            say((ok ? tr("Installed.") : installing[QStringLiteral("error")].toString()) + (before.isEmpty() ? QString() : QLatin1Char('\n') + tr("What was there before is listed in %1.").arg(QDir::toNativeSeparators(before))), ok);
        } else if (const QDateTime when = QDateTime::fromString(answer[QStringLiteral("searched")].toString(), Qt::ISODate); when.isValid()) {
            say(m_wasSearching ? tr("All drives have been searched.") : tr("All drives were searched on %1.").arg(QLocale().toString(when, QLocale::ShortFormat)));
        } else {
            say(tr("These are from the usual places. Search All Drives also finds those that lie elsewhere."));
        }
        m_wasSearching = isSearching;
        m_wasInstalling = isInstalling;
        showChosen();
        if (isSearching || isInstalling)
            m_timer->start();
    });
}

void PythonDialog::fill()
{
    const QString marked = current()[QStringLiteral("path")].toString();
    const QString used = m_answer[QStringLiteral("used")][part()].toString(), chosen = m_answer[QStringLiteral("chosen")][part()].toString();
    m_list->clear();
    QTreeWidgetItem *mark = nullptr;
    // Without a choice PicAnnotate takes the one that it has made.
    auto *automatic = new QTreeWidgetItem(m_list, {tr("Automatic: the one that PicAnnotate made")});
    if (chosen.isEmpty())
        mark = automatic;
    QVector<QJsonObject> all;
    for (const QJsonValue &one : m_answer[QStringLiteral("found")].toArray())
        all << one.toObject();
    // The one that can train at once is what somebody looks for.
    const QString mine = part();
    std::stable_sort(all.begin(), all.end(), [&mine](const QJsonObject &a, const QJsonObject &b) {
        const auto rank = [&mine](const QJsonObject &o) { return (o[QStringLiteral("enough")].toBool() ? 0 : 100) + int(o[QStringLiteral("lacks")][mine].toArray().size()) + (o[QStringLiteral("torch")].toString().isEmpty() ? 10 : 0); };
        return rank(a) < rank(b);
    });
    for (const QJsonObject &one : std::as_const(all)) {
        const QString path = one[QStringLiteral("path")].toString(), kind = one[QStringLiteral("kind")].toString(), torch = one[QStringLiteral("torch")].toString();
        const bool inside = kind == QLatin1String("program");
        if (inside && !m_all->isChecked() && path != used)
            continue;
        const QStringList lacks = texts(one[QStringLiteral("lacks")][mine]);
        const bool enough = one[QStringLiteral("enough")].toBool();
        auto *item = new QTreeWidgetItem(m_list, {QDir::toNativeSeparators(one[QStringLiteral("folder")].toString()),
                                                  kind == QLatin1String("venv") ? tr("venv") : kind == QLatin1String("conda") ? tr("conda") : inside ? tr("another program") : tr("installed"),
                                                  one[QStringLiteral("version")].toString(), torch,
                                                  !enough ? tr("Python 3.11 or newer") : lacks.isEmpty() ? tr("nothing") : lacks.join(QStringLiteral(", "))});
        item->setData(0, Qt::UserRole, one);
        item->setForeground(4, enough && lacks.isEmpty() ? QColor(0x12, 0xA5, 0x94) : QColor(0xf0, 0xb9, 0x5a));
        item->setToolTip(0, QDir::toNativeSeparators(path));
        if (path == used) {
            QFont font = item->font(0);
            font.setBold(true);
            item->setFont(0, font);
        }
        if (path == marked || (marked.isEmpty() && !chosen.isEmpty() && path == chosen))
            mark = item;
    }
    for (int column = 0; column < 4; ++column)
        m_list->resizeColumnToContents(column);
    m_list->setCurrentItem(mark ? mark : automatic);
    showChosen();
}

QJsonObject PythonDialog::current() const
{
    const QTreeWidgetItem *item = m_list->currentItem();
    return item ? item->data(0, Qt::UserRole).toJsonObject() : QJsonObject();
}

void PythonDialog::showChosen()
{
    const QJsonObject one = current();
    const bool searching = m_answer[QStringLiteral("searching")].toBool(), installing = m_answer[QStringLiteral("installing")][QStringLiteral("running")].toBool();
    const QString path = one[QStringLiteral("path")].toString(), used = m_answer[QStringLiteral("used")][part()].toString();
    const bool enough = one[QStringLiteral("enough")].toBool(), inside = one[QStringLiteral("kind")].toString() == QLatin1String("program");
    const QStringList lacks = texts(one[QStringLiteral("lacks")][part()]);
    m_search->setText(searching || installing ? tr("Stop") : tr("Search All Drives"));
    m_search->setEnabled(!m_answer.isEmpty());
    m_use->setEnabled(!installing && !m_answer.isEmpty() && (path.isEmpty() || enough));
    m_install->setEnabled(!installing && enough && !inside && !lacks.isEmpty());
    m_path->setEnabled(!installing && !m_answer.isEmpty());
    if (m_answer.isEmpty())
        m_about->clear();
    else if (path.isEmpty())
        m_about->setText(used.isEmpty() || !m_answer[QStringLiteral("chosen")][part()].toString().isEmpty()
                             ? tr("PicAnnotate uses the environment that it has made itself, where there is one.")
                             : tr("PicAnnotate uses %1.").arg(QDir::toNativeSeparators(used)));
    else if (!enough)
        m_about->setText(tr("Trainings need Python 3.11 or newer."));
    else if (inside)
        m_about->setText(tr("It belongs to another program. Better leave it alone: what is installed into it can break that program."));
    else if (lacks.isEmpty())
        m_about->setText(path == used ? tr("Trainings use this one.") : tr("It has everything for this training."));
    else
        m_about->setText(tr("For this training it lacks %1.").arg(lacks.join(QStringLiteral(", ")))
                         + (one[QStringLiteral("torch")].toString().isEmpty() ? QLatin1Char(' ') + tr("PyTorch is up to 8 GB.") : QString()));
}

void PythonDialog::use()
{
    if (!m_use->isEnabled())
        return;
    ask({{"op", "python.choose"}, {"detectors", detectors()}, {"path", current()[QStringLiteral("path")].toString()}}, [this](const QJsonObject &, const QString &error) {
        if (!error.isEmpty()) {
            say(error, false);
            return;
        }
        m_changed = true;
        accept();
    });
}

void PythonDialog::byPath()
{
    const QString path = s_path ? s_path() : QInputDialog::getText(this, tr("Python by Path"), tr("The folder of an environment on %1, or the Python in it:").arg(m_name));
    if (path.trimmed().isEmpty())
        return;
    ask({{"op", "python.choose"}, {"detectors", detectors()}, {"path", path.trimmed()}}, [this](const QJsonObject &, const QString &error) {
        if (error.isEmpty())
            m_changed = true;
        else
            say(error, false);
        if (error.isEmpty())
            look();
    });
}

void PythonDialog::install()
{
    const QJsonObject one = current();
    if (!m_install->isEnabled())
        return;
    m_install->setEnabled(false);
    say(tr("Asking pypi.org what that would change ..."));
    const QJsonObject about{{"detectors", detectors()}, {"path", one[QStringLiteral("path")].toString()}};
    QJsonObject question = about;
    question.insert(QStringLiteral("op"), QStringLiteral("python.plan"));
    ask(question, [this, one, about](const QJsonObject &plan, const QString &error) {
        showChosen();
        if (!error.isEmpty()) {
            say(error, false);
            return;
        }
        say(QString());
        const QStringList fresh = texts(plan[QStringLiteral("new")]);
        QStringList changed;
        for (const QJsonValue &each : plan[QStringLiteral("changed")].toArray())
            changed << tr("%1 from %2 to %3").arg(each[QStringLiteral("name")].toString(), each[QStringLiteral("from")].toString(), each[QStringLiteral("to")].toString());
        const bool torch = plan[QStringLiteral("torch")].toBool();
        const QString text = tr("Install into %1?").arg(QDir::toNativeSeparators(one[QStringLiteral("folder")].toString())) + QStringLiteral("\n\n")
                             + tr("New: %1.").arg(fresh.isEmpty() ? tr("nothing") : fresh.join(QStringLiteral(", "))) + QStringLiteral("\n\n")
                             + (torch ? tr("With PyTorch that is up to 8 GB. Other packages may change with it.")
                                      : tr("Changed: %1. PyTorch stays as it is.").arg(changed.isEmpty() ? tr("nothing") : changed.join(QStringLiteral(", "))))
                             + QStringLiteral("\n\n") + tr("It comes from pypi.org%1. A list of what is there now is kept in that folder.").arg(torch ? tr(" and pytorch.org") : QString());
        const bool yes = s_answer ? s_answer(text) : QMessageBox::question(this, tr("Install into This Environment"), text) == QMessageBox::Yes;
        if (!yes)
            return;
        QJsonObject begin = about;
        begin.insert(QStringLiteral("op"), QStringLiteral("python.install"));
        ask(begin, [this](const QJsonObject &, const QString &error) {
            if (!error.isEmpty()) {
                say(error, false);
                return;
            }
            m_wasInstalling = true;
            look();
        });
    }, 250000);
}
