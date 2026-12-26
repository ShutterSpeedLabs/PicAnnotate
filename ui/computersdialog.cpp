#include "computersdialog.h"

#include "recentpaths.h"
#include "partsdialog.h"
#include "theme.h"

#include "../remote/remotelink.h"
#include "../remote/workplace.h"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QThread>
#include <QVBoxLayout>

namespace {

const char kGuide[] = "https://github.com/ShutterSpeedLabs/PicAnnotate/blob/master/docs/REMOTE.md";

QString systemName(const QString &system)
{
    return system == QLatin1String("windows") ? QStringLiteral("Windows") : system == QLatin1String("mac") ? QStringLiteral("macOS") : system == QLatin1String("linux") ? QStringLiteral("Linux") : QString();
}

QString megabytes(const QString &path)
{
    qint64 sum = QFileInfo(path).isFile() ? QFileInfo(path).size() : 0;
    if (sum == 0) {
        QDirIterator all(path, QDir::Files, QDirIterator::Subdirectories);
        while (all.hasNext()) {
            all.next();
            sum += all.fileInfo().size();
        }
    }
    return QString::number(sum / 1000000);
}

} // namespace

std::function<bool(const RemoteComputer &, bool, QString *)> ComputersDialog::s_terminal;

ComputersDialog::ComputersDialog(QWidget *parent)
    : QDialog(parent)
    , m_list(new QListWidget(this))
    , m_add(new QPushButton(tr("Add a Computer"), this))
    , m_remove(new QPushButton(tr("Remove from List"), this))
    , m_details(new QWidget(this))
    , m_name(new QLineEdit(this))
    , m_host(new QLineEdit(this))
    , m_user(new QLineEdit(this))
    , m_key(new QLineEdit(this))
    , m_port(new QSpinBox(this))
    , m_state(new QLabel(this))
    , m_facts(new QLabel(this))
    , m_progress(new QProgressBar(this))
    , m_test(new QPushButton(tr("Test"), this))
    , m_setUp(new QPushButton(tr("Set Up..."), this))
    , m_hand(new QPushButton(tr("Connect by Hand"), this))
    , m_allow(new QPushButton(tr("Allow My Key"), this))
    , m_parts(new QPushButton(tr("What Is There..."), this))
    , m_takeAway(new QPushButton(tr("Take PicAnnotate Away..."), this))
    , m_cancel(new QPushButton(tr("Cancel"), this))
    , m_place(new QComboBox(this))
{
    setWindowTitle(tr("Computers"));
    setObjectName(QStringLiteral("computersDialog"));
    m_list->setObjectName(QStringLiteral("computersList"));
    m_add->setObjectName(QStringLiteral("computersAdd"));
    m_host->setObjectName(QStringLiteral("computerHost"));
    m_user->setObjectName(QStringLiteral("computerUser"));
    m_name->setObjectName(QStringLiteral("computerName"));
    m_test->setObjectName(QStringLiteral("computerTest"));
    m_setUp->setObjectName(QStringLiteral("computerSetUp"));
    m_state->setObjectName(QStringLiteral("computerState"));
    m_facts->setObjectName(QStringLiteral("computerFacts"));
    m_place->setObjectName(QStringLiteral("workPlace"));
    auto *intro = new QLabel(tr("This window can stay here while a stronger computer of yours does the heavy work: AI models, trainings, and models "
                                "that write or speak. The two are connected by SSH, which Linux, Windows and macOS have built in; it has to be switched on "
                                "there once. <a href=\"%1\">How that is done</a>").arg(QLatin1String(kGuide)), this);
    intro->setWordWrap(true);
    intro->setOpenExternalLinks(true);

    m_host->setPlaceholderText(tr("workstation, or 192.168.1.20"));
    m_name->setPlaceholderText(tr("what you call it"));
    m_user->setPlaceholderText(tr("empty: the same name as here"));
    m_key->setPlaceholderText(tr("empty: the one that SSH takes by itself"));
    m_port->setRange(0, 65535);
    m_port->setSpecialValueText(tr("usual (22)"));
    m_state->setWordWrap(true);
    m_state->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_facts->setWordWrap(true);
    m_facts->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_test->setToolTip(tr("Connects, and looks which system and graphics card there is"));
    m_setUp->setToolTip(tr("Puts this version of PicAnnotate there, into a folder of your account. Needs no administrator."));
    m_hand->setToolTip(tr("Opens a terminal that connects once. There you see the computer's fingerprint and say whether it is the right one."));
    m_allow->setObjectName(QStringLiteral("computerAllow"));
    m_allow->setToolTip(tr("Opens a terminal that puts your public SSH key there. It asks for your password of that computer once; PicAnnotate never sees it."));
    m_parts->setObjectName(QStringLiteral("computerParts"));
    m_parts->setToolTip(tr("What that computer has and lacks: driver, CUDA, Python with PyTorch, Ollama. Installs what you tick."));
    m_place->setToolTip(tr("Where AI models run and trainings are done"));

    auto *chooseKey = new QPushButton(tr("Choose..."), this);
    auto *keyRow = new QHBoxLayout;
    keyRow->addWidget(m_key, 1);
    keyRow->addWidget(chooseKey);
    auto *form = new QFormLayout;
    form->addRow(tr("Address:"), m_host);
    form->addRow(tr("Name:"), m_name);
    form->addRow(tr("User there:"), m_user);
    form->addRow(tr("Port:"), m_port);
    form->addRow(tr("Key file:"), keyRow);
    auto *first = new QHBoxLayout;
    first->addWidget(m_test);
    first->addWidget(m_setUp);
    first->addWidget(m_hand);
    first->addWidget(m_allow);
    first->addStretch();
    auto *second = new QHBoxLayout;
    second->addWidget(m_parts);
    second->addWidget(m_takeAway);
    second->addStretch();
    auto *working = new QHBoxLayout;
    working->addWidget(m_progress, 1);
    working->addWidget(m_cancel);
    m_progress->hide();
    m_cancel->hide();
    auto *right = new QVBoxLayout(m_details);
    right->setContentsMargins(8, 0, 0, 0);
    right->addLayout(form);
    right->addLayout(first);
    right->addWidget(m_state);
    right->addLayout(working);
    right->addWidget(m_facts);
    right->addLayout(second);
    right->addStretch();

    auto *left = new QWidget(this);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->addWidget(m_list, 1);
    leftLayout->addWidget(m_add);
    leftLayout->addWidget(m_remove);
    auto *splitter = new QSplitter(this);
    splitter->addWidget(left);
    splitter->addWidget(m_details);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 5);
    splitter->setChildrenCollapsible(false);
    auto *bottom = new QHBoxLayout;
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    bottom->addWidget(new QLabel(tr("Heavy work is done on:"), this));
    bottom->addWidget(m_place);
    bottom->addStretch();
    bottom->addWidget(buttons);
    auto *all = new QVBoxLayout(this);
    all->addWidget(intro);
    all->addWidget(splitter, 1);
    all->addLayout(bottom);
    resize(820, 520);
    for (QPushButton *button : findChildren<QPushButton *>())
        button->setAutoDefault(false);

    connect(buttons, &QDialogButtonBox::rejected, this, &ComputersDialog::reject);
    connect(m_list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
        if (item && !m_filling)
            showComputer(RemoteComputers::byId(item->data(Qt::UserRole).toString()));
    });
    connect(m_add, &QPushButton::clicked, this, [this] {
        RemoteComputer fresh;
        m_list->clearSelection();
        m_list->setCurrentItem(nullptr);
        showComputer(fresh);
        m_host->setFocus();
    });
    connect(m_remove, &QPushButton::clicked, this, [this] {
        const QString stays = m_current.isSetUp() ? tr("\n\nPicAnnotate stays there. To take it away as well, press \"%1\" first.").arg(m_takeAway->text().remove(QStringLiteral("..."))) : QString();
        if (QMessageBox::question(this, windowTitle(), tr("Take %1 out of the list?").arg(m_current.name) + stays) != QMessageBox::Yes)
            return;
        RemoteComputers::remove(m_current.id);
        WorkPlace::instance().computersChanged();
        fill(QString());
    });
    connect(chooseKey, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Choose Your Private SSH Key"), QDir::homePath() + QStringLiteral("/.ssh"));
        if (!path.isEmpty())
            m_key->setText(QDir::toNativeSeparators(RemoteComputers::privateKeyFile(path)));
    });
    connect(m_test, &QPushButton::clicked, this, &ComputersDialog::test);
    connect(m_host, &QLineEdit::returnPressed, this, &ComputersDialog::test);
    connect(m_setUp, &QPushButton::clicked, this, &ComputersDialog::setUp);
    connect(m_hand, &QPushButton::clicked, this, [this] { byHand(false); });
    connect(m_allow, &QPushButton::clicked, this, [this] { byHand(true); });
    connect(m_parts, &QPushButton::clicked, this, [this] { showParts({}); });
    connect(m_takeAway, &QPushButton::clicked, this, &ComputersDialog::takeAway);
    connect(m_cancel, &QPushButton::clicked, this, [this] {
        if (m_cancelled)
            *m_cancelled = true;
        m_cancel->setEnabled(false);
    });
    connect(m_host, &QLineEdit::textChanged, this, &ComputersDialog::updateButtons);
    connect(m_place, &QComboBox::activated, this, [this] { WorkPlace::instance().setComputer(m_place->currentData().toString()); });
    connect(&WorkPlace::instance(), &WorkPlace::changed, this, &ComputersDialog::fillPlaces);

    fill(WorkPlace::computerId());
    Theme::applyWindowChrome(this);
}

ComputersDialog::~ComputersDialog()
{
    if (m_cancelled)
        *m_cancelled = true;
}

void ComputersDialog::reject()
{
    if (m_cancelled) {
        if (QMessageBox::question(this, windowTitle(), tr("Something is still being done there. End it?")) != QMessageBox::Yes)
            return;
        if (m_cancelled)
            *m_cancelled = true;
    }
    QDialog::reject();
}

void ComputersDialog::fill(const QString &chosen)
{
    m_filling = true;
    m_list->clear();
    for (const RemoteComputer &one : RemoteComputers::all()) {
        auto *item = new QListWidgetItem(one.name, m_list);
        item->setData(Qt::UserRole, one.id);
        item->setToolTip(one.address());
        if (one.id == chosen)
            m_list->setCurrentItem(item);
    }
    if (!m_list->currentItem() && m_list->count() > 0)
        m_list->setCurrentRow(0);
    m_filling = false;
    showComputer(m_list->currentItem() ? RemoteComputers::byId(m_list->currentItem()->data(Qt::UserRole).toString()) : RemoteComputer());
    fillPlaces();
}

void ComputersDialog::fillPlaces()
{
    const QSignalBlocker blocker(m_place);
    m_place->clear();
    m_place->addItem(tr("This computer"), QString());
    for (const RemoteComputer &one : RemoteComputers::all()) {
        if (one.isSetUp())
            m_place->addItem(one.name, one.id);
    }
    m_place->setCurrentIndex(std::max(0, m_place->findData(WorkPlace::computerId())));
}

void ComputersDialog::showComputer(const RemoteComputer &computer)
{
    m_current = computer;
    m_about = QJsonObject();
    m_host->setText(computer.host);
    m_name->setText(computer.name);
    m_user->setText(computer.user);
    m_port->setValue(computer.port);
    m_key->setText(QDir::toNativeSeparators(computer.keyFile));
    if (computer.host.isEmpty())
        showState(tr("Enter the address of the other computer and press Test."), true);
    else if (!computer.isSetUp())
        showState(tr("Not set up yet. Press Test."), true);
    else
        showState(QString(), true);
    if (const RemoteLink *link = computer.isSetUp() && WorkPlace::computerId() == computer.id ? WorkPlace::linkTo(computer.id) : nullptr) {
        if (link->state() == RemoteLink::State::Ready)
            m_about = link->about();
        else if (link->state() == RemoteLink::State::Failed)
            showState(link->problem(), false);
    }
    showAbout(m_about);
    updateButtons();
}

RemoteComputer ComputersDialog::entered() const
{
    RemoteComputer now = m_current;
    now.host = m_host->text().trimmed();
    now.user = m_user->text().trimmed();
    // "anna@workstation" is how it is written everywhere else.
    if (const qsizetype at = now.host.lastIndexOf(QLatin1Char('@')); at > 0) {
        now.user = now.host.left(at);
        now.host = now.host.mid(at + 1);
    }
    now.name = m_name->text().trimmed();
    if (now.name.isEmpty())
        now.name = now.host;
    now.port = m_port->value();
    now.keyFile = RemoteComputers::privateKeyFile(QDir::fromNativeSeparators(m_key->text().trimmed()));
    return now;
}

bool ComputersDialog::keep()
{
    RemoteComputer now = entered();
    if (const QString wrong = RemoteComputers::problem(now); !wrong.isEmpty()) {
        showState(wrong, false);
        return false;
    }
    if (now.host != m_current.host || now.user != m_current.user || now.port != m_current.port) {
        // It may be another computer altogether.
        now.system.clear();
        now.shell.clear();
        now.program.clear();
        now.version.clear();
        now.card.clear();
    }
    m_key->setText(QDir::toNativeSeparators(now.keyFile));
    const bool fresh = now.id.isEmpty();
    if (fresh)
        now = RemoteComputers::add(now);
    else
        RemoteComputers::save(now);
    m_current = now;
    if (fresh || m_list->currentItem() == nullptr || m_list->currentItem()->text() != now.name)
        fill(now.id);
    WorkPlace::instance().computersChanged();
    return true;
}

void ComputersDialog::showState(const QString &text, bool good)
{
    m_state->setStyleSheet(good ? QString() : QStringLiteral("color: #f0b95a;"));
    m_state->setText(text);
    m_state->setVisible(!text.isEmpty());
}

void ComputersDialog::showAbout(const QJsonObject &about)
{
    QStringList lines;
    const QString system = about[QStringLiteral("system")].toString(systemName(m_current.system));
    if (!system.isEmpty())
        lines << tr("System: %1").arg(system);
    QString card = about[QStringLiteral("card")].toString();
    const double memory = about[QStringLiteral("memory_gb")].toDouble();
    if (card.isEmpty())
        card = m_current.card;
    if (card.isEmpty() && !about[QStringLiteral("cards")].toArray().isEmpty())
        card = about[QStringLiteral("cards")].toArray().first().toString();
    if (!card.isEmpty()) {
        lines << (memory > 0 ? tr("Graphics card: %1, %2 of %3 GB in use").arg(card).arg(about[QStringLiteral("memory_used_gb")].toDouble(), 0, 'f', 1).arg(memory, 0, 'f', 0)
                             : tr("Graphics card: %1").arg(card));
    }
    if (!about.isEmpty()) {
        lines << (about[QStringLiteral("trying")].toBool() ? tr("Models run on: it is trying the graphics card; until then on the processor")
                                                           : tr("Models run on: %1").arg(executionProviderDisplayName(executionProviderFromString(about[QStringLiteral("provider")].toString()))));
        if (about.contains(QStringLiteral("session")) && about[QStringLiteral("session")].toInt() == 0)
            lines << tr("Windows runs it outside of the session at the screen, where the graphics card may be missing (%1). Log in at the screen of that computer, then press Send Anew.")
                         .arg(about[QStringLiteral("why_there")].toString());
        lines << tr("Free on its disk: %1 GB").arg(about[QStringLiteral("disk_free_gb")].toDouble(), 0, 'f', 0);
    }
    if (m_current.isSetUp())
        lines << tr("PicAnnotate %1 is in %2").arg(m_current.version, m_current.program);
    m_facts->setText(lines.join(QLatin1Char('\n')));
    m_facts->setVisible(!lines.isEmpty());
}

void ComputersDialog::updateButtons()
{
    const bool busy = m_cancelled != nullptr;
    const bool some = !m_host->text().trimmed().isEmpty();
    for (QWidget *widget : {static_cast<QWidget *>(m_list), static_cast<QWidget *>(m_add), static_cast<QWidget *>(m_name), static_cast<QWidget *>(m_host), static_cast<QWidget *>(m_user),
                            static_cast<QWidget *>(m_key), static_cast<QWidget *>(m_port), static_cast<QWidget *>(m_place)})
        widget->setEnabled(!busy);
    m_remove->setEnabled(!busy && !m_current.id.isEmpty());
    m_test->setEnabled(!busy && some);
    m_hand->setEnabled(!busy && some);
    m_allow->setEnabled(!busy && some);
    m_setUp->setEnabled(!busy && some && !m_current.system.isEmpty());
    m_setUp->setText(m_current.isSetUp() && m_current.version != QLatin1String(APP_VERSION) ? tr("Update...") : m_current.isSetUp() ? tr("Send Anew...") : tr("Set Up..."));
    m_parts->setVisible(m_current.isSetUp());
    m_parts->setEnabled(!busy);
    m_takeAway->setVisible(m_current.isSetUp());
    m_takeAway->setEnabled(!busy);
    m_progress->setVisible(busy);
    m_cancel->setVisible(busy);
}

void ComputersDialog::run(const QString &text, const Work &work, const std::function<void(const Outcome &)> &done)
{
    m_cancelled = std::make_shared<std::atomic_bool>(false);
    m_cancel->setEnabled(true);
    m_progress->setRange(0, 0);
    showState(text, true);
    updateButtons();
    const QPointer<ComputersDialog> self(this);
    const auto cancelled = m_cancelled;
    QThread *thread = QThread::create([self, cancelled, work, done] {
        const Outcome outcome = work([self, cancelled](const QString &now, double share) {
            QMetaObject::invokeMethod(qApp, [self, cancelled, now, share] {
                if (!self || self->m_cancelled != cancelled)
                    return;
                self->showState(now, true);
                self->m_progress->setRange(0, share < 0 ? 0 : 1000);
                self->m_progress->setValue(int(share * 1000));
            }, Qt::QueuedConnection);
            return !cancelled->load();
        });
        QMetaObject::invokeMethod(qApp, [self, cancelled, outcome, done] {
            if (!self || self->m_cancelled != cancelled)
                return;
            self->m_cancelled.reset();
            self->updateButtons();
            done(outcome);
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

ComputersDialog::Outcome ComputersDialog::lookAt(RemoteComputer computer)
{
    Outcome outcome;
    outcome.ok = RemoteSetup::look(&computer, &outcome.error, &outcome.code);
    outcome.computer = computer;
    if (!outcome.ok || !computer.isSetUp())
        return outcome;
    // The helper itself, over the connection that work goes through.
    RemoteComputers::save(computer);
    RemoteLink *link = WorkPlace::linkTo(computer.id);
    if (!link)
        return outcome;
    link->setComputer(computer);
    const RemoteAnswer hello = link->call({{"op", "hello"}}, {}, 30000);
    outcome.about = hello.data;
    if (!hello.ok) {
        outcome.ok = false;
        outcome.error = hello.error;
        outcome.code = link->problemCode();
    } else if (const QString card = hello.data[QStringLiteral("card")].toString(); !card.isEmpty()) {
        outcome.computer.card = card;
    }
    return outcome;
}

void ComputersDialog::test()
{
    if (m_cancelled || !keep())
        return;
    run(tr("Connecting to %1 ...").arg(m_current.name), [computer = m_current](const RemoteSetup::Progress &) { return lookAt(computer); }, [this](const Outcome &outcome) {
        RemoteComputers::save(outcome.computer);
        m_current = outcome.computer;
        m_about = outcome.about;
        fillPlaces();
        showAbout(m_about);
        updateButtons();
        if (!outcome.ok) {
            showState(outcome.error, false);
            return;
        }
        if (!m_current.isSetUp())
            showState(tr("%1 answers. PicAnnotate is not there yet: press Set Up.").arg(m_current.name), true);
        else if (m_current.version != QLatin1String(APP_VERSION))
            showState(tr("It works. PicAnnotate there is version %1 and here %2: press Update.").arg(m_current.version, QStringLiteral(APP_VERSION)), true);
        else
            showState(tr("It works. Choose %1 at the bottom to have the heavy work done there.").arg(m_current.name), true);
        lookForParts();
    });
}

void ComputersDialog::setUp()
{
    if (m_cancelled || !keep())
        return;
    if (m_current.system.isEmpty()) {
        test();
        return;
    }
#if defined(Q_OS_WIN)
    const QString here = QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    const QString here = QStringLiteral("mac");
#else
    const QString here = QStringLiteral("linux");
#endif
    QString why;
    if (here == m_current.system) {
        const QString own = RemoteSetup::ownFolder(&why);
        if (!own.isEmpty()) {
            if (QMessageBox::question(this, windowTitle(), tr("A copy of this PicAnnotate goes to %1, %2 MB, into the folder picannotate/helper-app of your account there. "
                                                              "Nothing else there is changed, and no administrator is needed. Go on?").arg(m_current.name, megabytes(own))) == QMessageBox::Yes)
                send(own);
            return;
        }
    } else {
        why = tr("%1 has another system than this computer, so it needs the file for %2.").arg(m_current.name, systemName(m_current.system));
    }
    // From the published version, where there is one.
    const QString system = m_current.system;
    const auto found = std::make_shared<QJsonObject>();
    run(tr("Looking for the published version ..."), [system, found](const RemoteSetup::Progress &) {
        Outcome outcome;
        *found = RemoteSetup::published(system, &outcome.error);
        outcome.ok = !found->isEmpty();
        return outcome;
    }, [this, found, why](const Outcome &outcome) {
        if (!outcome.ok) {
            choosePackage(why + QLatin1Char(' ') + outcome.error);
            return;
        }
        const QString name = (*found)[QStringLiteral("name")].toString();
        const QString to = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/installers/") + name;
        QMessageBox box(QMessageBox::Question, windowTitle(), tr("%1\n\nDownload %2 (%3 MB) from github.com, and send it to %4?").arg(why, name).arg((*found)[QStringLiteral("size")].toInteger() / 1000000).arg(m_current.name), QMessageBox::Cancel, this);
        QPushButton *fetch = box.addButton(tr("Download and Send"), QMessageBox::AcceptRole);
        QPushButton *choose = box.addButton(tr("I Have the File..."), QMessageBox::ActionRole);
        box.exec();
        if (box.clickedButton() == choose) {
            choosePackage(QString());
        } else if (box.clickedButton() == fetch) {
            run(tr("Downloading %1 ...").arg(name), [what = *found, to](const RemoteSetup::Progress &progress) {
                Outcome loaded;
                loaded.ok = RemoteSetup::download(what, to, progress, &loaded.error);
                return loaded;
            }, [this, to](const Outcome &loaded) {
                if (loaded.ok)
                    send(to);
                else
                    showState(loaded.error, false);
            });
        }
    });
}

void ComputersDialog::choosePackage(const QString &why)
{
    const QString name = RemoteSetup::packageName(m_current.system);
    if (!why.isEmpty()
        && QMessageBox::information(this, windowTitle(), tr("%1\n\nChoose the file %2 yourself. It is made by tools/package/package.sh on a computer with that system, or lies among the results "
                                                            "of a build on GitHub.\n\nOn Ubuntu there is another way: the setup script of the project makes PicAnnotate there, and Test then finds it.").arg(why, name),
                                    QMessageBox::Open | QMessageBox::Cancel) != QMessageBox::Open) {
        showState(tr("PicAnnotate is not on %1 yet.").arg(m_current.name), true);
        return;
    }
    const QString filter = m_current.system == QLatin1String("windows") ? tr("Setup program (*.exe)") : m_current.system == QLatin1String("mac") ? tr("Disk image (*.dmg)") : tr("AppImage or package (*.AppImage *.deb)");
    const QString path = QFileDialog::getOpenFileName(this, tr("Choose %1").arg(name), QStandardPaths::writableLocation(QStandardPaths::DownloadLocation), filter);
    if (path.isEmpty())
        showState(tr("PicAnnotate is not on %1 yet.").arg(m_current.name), true);
    else
        send(path);
}

void ComputersDialog::send(const QString &package)
{
    if (RemoteLink *link = WorkPlace::linkTo(m_current.id); link && link->state() == RemoteLink::State::Ready)
        link->disconnectNow();
    run(tr("Sending PicAnnotate to %1 ...").arg(m_current.name), [computer = m_current, package](const RemoteSetup::Progress &progress) {
        Outcome outcome;
        RemoteComputer now = computer;
        outcome.ok = RemoteSetup::install(&now, package, progress, &outcome.error);
        outcome.computer = now;
        return outcome.ok ? lookAt(now) : outcome;
    }, [this](const Outcome &outcome) {
        RemoteComputers::save(outcome.computer);
        m_current = outcome.computer;
        m_about = outcome.about;
        WorkPlace::instance().computersChanged();
        fillPlaces();
        showAbout(m_about);
        updateButtons();
        if (outcome.ok) {
            showState(tr("PicAnnotate is on %1 now and works. Choose %1 at the bottom to have the heavy work done there.").arg(m_current.name), true);
            lookForParts();
        } else {
            showState(outcome.error, false);
        }
    });
}

void ComputersDialog::lookForParts()
{
    RemoteLink *link = WorkPlace::linkTo(m_current.id);
    if (!link || !m_current.isSetUp())
        return;
    // By itself the list opens only when it has something new to say.
    link->ask({{"op", "parts.look"}}, {}, this, [this, id = m_current.id](const RemoteAnswer &answer) {
        if (!answer.ok || id != m_current.id || m_cancelled || !isVisible())
            return;
        const QVector<RemoteParts::Part> parts = RemoteParts::from(answer.data);
        if (RemoteParts::isNews(id, parts) && !findChild<PartsDialog *>())
            showParts(answer.data);
        else
            RemoteParts::setShown(id, parts);
    }, 90000);
}

void ComputersDialog::showParts(const QJsonObject &known)
{
    auto *dialog = new PartsDialog(m_current, known, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    // The card may have been found or tried anew meanwhile.
    connect(dialog, &QDialog::finished, this, [this] {
        if (RemoteLink *link = WorkPlace::linkTo(m_current.id); link && !m_cancelled) {
            link->ask({{"op", "hello"}}, {}, this, [this, id = m_current.id](const RemoteAnswer &answer) {
                if (!answer.ok || id != m_current.id)
                    return;
                m_about = answer.data;
                showAbout(m_about);
                updateButtons();
            });
        }
    });
    dialog->open();
}

void ComputersDialog::takeAway()
{
    QMessageBox box(QMessageBox::Question, windowTitle(), tr("Take away from %1 what PicAnnotate put there?\n\nThe program, the images and the trainings that were sent go. "
                                                             "Finished models that were fetched stay on this computer. What you installed there yourself stays.").arg(m_current.name), QMessageBox::Cancel, this);
    QPushButton *some = box.addButton(tr("Take It Away"), QMessageBox::AcceptRole);
    QPushButton *everything = box.addButton(tr("Models and Python Too"), QMessageBox::DestructiveRole);
    everything->setToolTip(tr("Also the AI models that were downloaded there, and the Python for training"));
    box.exec();
    if (box.clickedButton() != some && box.clickedButton() != everything)
        return;
    const bool models = box.clickedButton() == everything;
    if (WorkPlace::computerId() == m_current.id)
        WorkPlace::instance().setComputer(QString());
    if (RemoteLink *link = WorkPlace::linkTo(m_current.id))
        link->disconnectNow();
    run(tr("Taking it away ..."), [computer = m_current, models](const RemoteSetup::Progress &) {
        Outcome outcome;
        outcome.computer = computer;
        outcome.ok = RemoteSetup::uninstall(&outcome.computer, models, &outcome.error);
        return outcome;
    }, [this](const Outcome &outcome) {
        RemoteComputers::save(outcome.computer);
        m_current = outcome.computer;
        m_about = QJsonObject();
        WorkPlace::instance().computersChanged();
        fillPlaces();
        showAbout(m_about);
        updateButtons();
        showState(outcome.ok ? tr("It is gone from %1.").arg(m_current.name) : outcome.error, outcome.ok);
    });
}

void ComputersDialog::byHand(bool allowKey)
{
    if (!keep())
        return;
    RemoteComputer there = m_current;
    // Before the key is there, nobody could look. Which way the key takes depends on it.
    if (allowKey && there.system.isEmpty()) {
        QMessageBox ask(QMessageBox::Question, windowTitle(), tr("Which system does %1 have?").arg(there.name), QMessageBox::Cancel, this);
        ask.setObjectName(QStringLiteral("whichSystem"));
        ask.setInformativeText(tr("The key goes to another place on each."));
        const QAbstractButton *windows = ask.addButton(tr("Windows"), QMessageBox::AcceptRole);
        const QAbstractButton *others = ask.addButton(tr("Linux or macOS"), QMessageBox::AcceptRole);
        ask.exec();
        if (ask.clickedButton() != windows && ask.clickedButton() != others)
            return;
        there.system = ask.clickedButton() == windows ? QStringLiteral("windows") : QStringLiteral("linux");
    }
    QString error;
    if (s_terminal ? s_terminal(there, allowKey, &error) : RemoteComputers::openTerminal(there, allowKey, &error))
        showState(tr("A terminal has been opened. When it says that it is done, press Test."), true);
    else
        showState(error, false);
}
