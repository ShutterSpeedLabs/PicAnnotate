#include "partsdialog.h"

#include "pythondialog.h"
#include "theme.h"

#include "../remote/remoteweb.h"
#include "../remote/workplace.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QStyle>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <utility>

std::function<bool(const RemoteComputer &, const QString &, QString *)> PartsDialog::s_terminal;

namespace {

QString sizeText(double bytes)
{
    return bytes <= 0 ? QString() : bytes < 1e9 ? PartsDialog::tr("%1 MB").arg(bytes / 1e6, 0, 'f', 0) : PartsDialog::tr("%1 GB").arg(QLocale().toString(bytes / 1e9, 'f', 1));
}

} // namespace

PartsDialog::PartsDialog(const RemoteComputer &computer, const QJsonObject &known, QWidget *parent)
    : QDialog(parent)
    , m_computer(computer)
    , m_list(new QTreeWidget(this))
    , m_intro(new QLabel(tr("What %1 has and lacks for the work of PicAnnotate. Tick what you want there; nothing is installed without a tick.").arg(computer.name), this))
    , m_about(new QLabel(this))
    , m_sum(new QLabel(this))
    , m_state(new QLabel(this))
    , m_progress(new QProgressBar(this))
    , m_install(new QPushButton(tr("Install"), this))
    , m_again(new QPushButton(tr("Look Again"), this))
    , m_python(new QPushButton(tr("Choose Python..."), this))
    , m_stop(new QPushButton(tr("Stop"), this))
    , m_close(new QPushButton(tr("Close"), this))
    , m_timer(new QTimer(this))
{
    setObjectName(QStringLiteral("partsDialog"));
    setWindowTitle(tr("What Is on %1").arg(computer.name));
    m_list->setObjectName(QStringLiteral("partsList"));
    m_install->setObjectName(QStringLiteral("partsInstall"));
    m_again->setObjectName(QStringLiteral("partsLook"));
    m_stop->setObjectName(QStringLiteral("partsStop"));
    m_state->setObjectName(QStringLiteral("partsState"));
    m_sum->setObjectName(QStringLiteral("partsSum"));
    m_about->setObjectName(QStringLiteral("partsAbout"));
    m_list->setHeaderLabels({tr("Part"), tr("State"), tr("Download")});
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setIconSize(QSize(13, 13));
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_list->header()->setStretchLastSection(false);
    for (QLabel *label : {m_intro, m_about, m_state, m_sum})
        label->setWordWrap(true);
    // The window must not jump when another line is chosen.
    m_about->setMinimumHeight(3 * m_about->fontMetrics().lineSpacing());
    m_about->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_state->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_python->setObjectName(QStringLiteral("partsPython"));
    m_python->setToolTip(tr("The Pythons and environments of that computer, on all its drives, and which one trainings use"));
    m_install->setDefault(true);

    auto *working = new QHBoxLayout;
    working->addWidget(m_progress, 1);
    working->addWidget(m_stop);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_again);
    buttons->addWidget(m_python);
    buttons->addStretch();
    buttons->addWidget(m_install);
    buttons->addWidget(m_close);
    auto *all = new QVBoxLayout(this);
    all->addWidget(m_intro);
    all->addWidget(m_list, 1);
    all->addWidget(m_about);
    all->addWidget(m_sum);
    all->addWidget(m_state);
    all->addLayout(working);
    all->addLayout(buttons);
    resize(780, 440);

    connect(m_list, &QTreeWidget::itemChanged, this, &PartsDialog::updateButtons);
    connect(m_list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) { m_about->setText(item ? item->data(0, Qt::UserRole + 1).toString() : QString()); });
    connect(m_again, &QPushButton::clicked, this, &PartsDialog::look);
    connect(m_python, &QPushButton::clicked, this, [this] {
        const QTreeWidgetItem *item = m_list->currentItem();
        PythonDialog dialog(m_computer.id, !item || item->data(0, Qt::UserRole).toString() != QLatin1String("language"), this);
        dialog.exec();
        if (dialog.hasChanged())
            look();
    });
    connect(m_install, &QPushButton::clicked, this, &PartsDialog::install);
    connect(m_close, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_stop, &QPushButton::clicked, this, [this] {
        m_stop->setEnabled(false);
        if (RemoteLink *link = WorkPlace::linkTo(m_computer.id))
            link->tell({{"op", "parts.cancel"}});
        say(tr("Stopping ..."));
    });
    m_timer->setInterval(700);
    connect(m_timer, &QTimer::timeout, this, &PartsDialog::ask);

    if (known.isEmpty())
        QTimer::singleShot(0, this, &PartsDialog::look);
    else
        fill(known);
    updateButtons();
    Theme::applyWindowChrome(this);
}

PartsDialog::~PartsDialog()
{
    // For a terminal the other computer may use the internet of this one as long as this window is
    // open. What it installs by itself keeps it until that is over.
    if (RemoteLink *link = WorkPlace::linkTo(m_computer.id))
        RemoteWeb::allow(link, false);
}

void PartsDialog::say(const QString &text, bool good)
{
    m_state->setStyleSheet(good ? QString() : QStringLiteral("color: #f0b95a;"));
    m_state->setText(text);
    m_state->setVisible(!text.isEmpty());
}

void PartsDialog::look()
{
    RemoteLink *link = WorkPlace::linkTo(m_computer.id);
    if (m_looking || !link)
        return;
    m_looking = true;
    say(tr("Looking at %1 ...").arg(m_computer.name));
    updateButtons();
    link->ask({{"op", "parts.look"}}, {}, this, [this](const RemoteAnswer &answer) {
        m_looking = false;
        if (answer.ok) {
            say(QString());
            fill(answer.data);
            if (!m_wrong.isEmpty())
                say(std::exchange(m_wrong, {}), false);
        } else {
            say(answer.error, false);
        }
        updateButtons();
    }, 90000);
}

void PartsDialog::fill(const QJsonObject &answer)
{
    m_answer = answer;
    m_parts = RemoteParts::from(answer);
    RemoteParts::setShown(m_computer.id, m_parts);
    const QSignalBlocker quiet(m_list);
    m_list->clear();
    bool all = true;
    for (const RemoteParts::Part &part : std::as_const(m_parts)) {
        auto *item = new QTreeWidgetItem(m_list, {part.name, part.state, part.there ? QString() : sizeText(part.bytes)});
        item->setData(0, Qt::UserRole, part.id);
        item->setData(0, Qt::UserRole + 1, part.about);
        item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        item->setForeground(1, part.there ? QColor(0x12, 0xA5, 0x94) : QColor(0xf0, 0xb9, 0x5a));
        for (int column = 0; column < 3; ++column)
            item->setToolTip(column, part.about);
        // Only what can be done has a box to tick.
        if (part.way == RemoteParts::Part::Way::Here || part.way == RemoteParts::Part::Way::Terminal) {
            item->setCheckState(0, part.advised ? Qt::Checked : Qt::Unchecked);
        } else {
            item->setFlags(item->flags() & ~Qt::ItemIsUserCheckable);
            item->setIcon(0, style()->standardIcon(part.there ? QStyle::SP_DialogApplyButton : QStyle::SP_MessageBoxInformation));
        }
        all = all && part.there;
    }
    m_list->setCurrentItem(m_list->topLevelItem(0));
    m_about->setText(m_parts.isEmpty() ? QString() : m_parts.first().about);
    if (all)
        say(tr("Everything is there."));
    else if (!answer[QStringLiteral("online")].toBool())
        say(tr("%1 has no internet now. What it needs is fetched through this computer, by the same connection.").arg(m_computer.name));
    if (answer[QStringLiteral("running")].toBool() && !m_running) {
        m_running = true;       // begun by this window before it was closed
        m_timer->start();
    }
    leadAgain(answer);
    updateButtons();
}

QStringList PartsDialog::ticked() const
{
    QStringList ids;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        const QTreeWidgetItem *item = m_list->topLevelItem(i);
        if (item->flags().testFlag(Qt::ItemIsUserCheckable) && item->checkState(0) == Qt::Checked)
            ids << item->data(0, Qt::UserRole).toString();
    }
    return ids;
}

void PartsDialog::updateButtons()
{
    const QStringList ids = ticked();
    double sum = 0;
    for (const RemoteParts::Part &part : std::as_const(m_parts))
        sum += ids.contains(part.id) ? part.bytes : 0;
    const double free = m_answer[QStringLiteral("disk_free_gb")].toDouble() * 1e9;
    // Packed and unpacked at the same time for a while.
    const bool full = sum * 2 > free && sum > 0;
    m_sum->setVisible(!m_parts.isEmpty());
    m_sum->setStyleSheet(full ? QStringLiteral("color: #f0b95a;") : QString());
    m_sum->setText(full ? tr("Ticked: about %1. That may be too much for its disk: %2 are free.").arg(sizeText(sum), sizeText(free))
                        : tr("Ticked: about %1. Free on its disk: %2.").arg(sum > 0 ? sizeText(sum) : tr("nothing"), sizeText(free)));
    m_install->setEnabled(!ids.isEmpty() && !m_looking && !m_running);
    m_again->setEnabled(!m_looking && !m_running);
    m_python->setEnabled(!m_looking && !m_running && !m_answer.isEmpty());
    m_list->setEnabled(!m_running);
    m_progress->setVisible(m_running || m_looking);
    if (m_looking)
        m_progress->setRange(0, 0);
    m_stop->setVisible(m_running);
}

void PartsDialog::leadAgain(const QJsonObject &answer)
{
    m_through = answer[QStringLiteral("through")].toBool();
    // Begun through a program that was closed since, or that has lost its way.
    if (RemoteLink *link = WorkPlace::linkTo(m_computer.id); link && m_through && !answer[QStringLiteral("led")].toBool())
        RemoteWeb::whileInstalling(link);
}

void PartsDialog::install()
{
    const QStringList ids = ticked();
    if (ids.isEmpty() || m_running)
        return;
    QStringList here, terminal;
    bool again = false;
    for (const RemoteParts::Part &part : std::as_const(m_parts)) {
        if (!ids.contains(part.id))
            continue;
        (part.way == RemoteParts::Part::Way::Terminal ? terminal : here) << part.id;
        again = again || part.again;
    }
    // Its model comes in the same terminal: there is no Ollama to ask before.
    if (terminal.contains(QLatin1String("ollama")) && here.removeAll(QStringLiteral("model")) > 0)
        terminal << QStringLiteral("model");
    if (!terminal.isEmpty()) {
        RemoteLink *link = WorkPlace::linkTo(m_computer.id);
        if (m_answer[QStringLiteral("online")].toBool() || !link) {
            openTerminal(terminal, 0);
        } else {
            RemoteWeb::allow(link, true);
            link->ask({{"op", "parts.web"}}, {}, this, [this, terminal](const RemoteAnswer &answer) {
                if (answer.ok)
                    openTerminal(terminal, answer.data[QStringLiteral("port")].toInt());
                else
                    say(answer.error, false);
            });
        }
    }
    if (!here.isEmpty())
        begin(here, again);
}

void PartsDialog::openTerminal(const QStringList &ids, int port)
{
    const QString command = RemoteParts::command(ids, m_answer[QStringLiteral("parts")][QStringLiteral("model")][QStringLiteral("name")].toString(), port);
    QString error;
    const bool opened = s_terminal ? s_terminal(m_computer, command, &error) : RemoteComputers::openTerminal(m_computer, false, &error, command);
    if (!opened)
        say(error, false);
    else if (!m_running)
        say(tr("A terminal has been opened. Type your password of %1 there. When it says that it is done, press Look Again.").arg(m_computer.name)
            + (port > 0 ? QLatin1Char(' ') + tr("Leave this window open meanwhile.") : QString()));
}

void PartsDialog::begin(const QStringList &here, bool again)
{
    RemoteLink *link = WorkPlace::linkTo(m_computer.id);
    if (!link)
        return;
    const bool through = !m_answer[QStringLiteral("online")].toBool();
    if (through)
        RemoteWeb::whileInstalling(link);
    m_through = through;
    m_running = true;
    m_lost = 0;
    m_stop->setEnabled(true);
    m_progress->setRange(0, 0);
    say(tr("Beginning ..."));
    updateButtons();
    link->ask({{"op", "parts.install"}, {"what", QJsonArray::fromStringList(here)}, {"model", m_answer[QStringLiteral("parts")][QStringLiteral("model")][QStringLiteral("name")]},
               {"through", through}, {"again", again}}, {}, this, [this, link, through](const RemoteAnswer &answer) {
        if (answer.ok) {
            m_timer->start();
            return;
        }
        if (through)
            RemoteWeb::whileInstalling(link, false);
        m_running = false;
        say(answer.error, false);
        updateButtons();
    });
}

void PartsDialog::ask()
{
    RemoteLink *link = WorkPlace::linkTo(m_computer.id);
    if (!link)
        return;
    m_timer->stop();
    link->ask({{"op", "parts.state"}}, {}, this, [this](const RemoteAnswer &answer) {
        if (!answer.ok) {
            // It goes on there without a connection, or waits for it.
            if (++m_lost < 60) {
                say(m_through ? tr("No connection at the moment. The installing goes on as soon as it is back.") : tr("No connection at the moment. The installing goes on there."), false);
                m_timer->start(3000);
                return;
            }
            m_running = false;
            say(answer.error, false);
            updateButtons();
            return;
        }
        m_lost = 0;
        leadAgain(answer.data);
        if (!answer.data[QStringLiteral("running")].toBool()) {
            over(answer.data[QStringLiteral("results")].toObject());
            return;
        }
        const double share = answer.data[QStringLiteral("share")].toDouble(-1.0);
        m_progress->setRange(0, share < 0 ? 0 : 1000);
        m_progress->setValue(int(share * 1000));
        const QString text = answer.data[QStringLiteral("text")].toString();
        const int left = answer.data[QStringLiteral("left")].toInt();
        say((text.isEmpty() ? tr("Working ...") : text) + (left > 0 ? QLatin1Char('\n') + tr("%n more after this.", nullptr, left) : QString()));
        m_timer->start(700);
    }, 15000);
}

void PartsDialog::over(const QJsonObject &results)
{
    m_running = false;
    QStringList wrong;
    bool cuda = false;
    for (auto it = results.begin(); it != results.end(); ++it) {
        const bool ok = it.value()[QStringLiteral("ok")].toBool();
        cuda = cuda || (ok && it.key() == QLatin1String("cuda"));
        if (ok)
            continue;
        QString name = it.key();
        for (const RemoteParts::Part &part : std::as_const(m_parts)) {
            if (part.id == it.key())
                name = part.name;
        }
        wrong << tr("%1: %2").arg(name, it.value()[QStringLiteral("error")].toString());
    }
    m_wrong = wrong.join(QLatin1Char('\n'));
    updateButtons();
    // Models run with CUDA from the next start of the program there on.
    if (cuda) {
        if (RemoteLink *link = WorkPlace::linkTo(m_computer.id)) {
            link->ask({{"op", "quit"}}, {}, this, [this](const RemoteAnswer &) { QTimer::singleShot(1500, this, &PartsDialog::look); });
            return;
        }
    }
    look();
}
