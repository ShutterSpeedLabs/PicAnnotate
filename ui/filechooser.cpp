#include "filechooser.h"

#include "theme.h"

#include "../core/naturalorder.h"
#include "../remote/computerfacts.h"
#include "../remote/helperdisk.h"
#include "../remote/workplace.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QShortcut>
#include <QSplitter>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QStyle>
#include <QThread>
#include <QThreadPool>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>

QStringList FileChooser::s_copied;

namespace {

bool hasOthers()
{
    const QVector<RemoteComputer> all = RemoteComputers::all();
    return std::any_of(all.cbegin(), all.cend(), [](const RemoteComputer &one) { return one.isSetUp(); });
}

// "Images (*.png *.jpg)" -> "*.png", "*.jpg"
QStringList patternsIn(const QString &filter)
{
    static const QRegularExpression inside(QStringLiteral("\\(([^)]*)\\)\\s*$"));
    const QString text = inside.match(filter).hasMatch() ? inside.match(filter).captured(1) : filter;
    QStringList list = text.split(QRegularExpression(QStringLiteral("[\\s;]+")), Qt::SkipEmptyParts);
    if (list.contains(QStringLiteral("*")) || list.contains(QStringLiteral("*.*")))
        list.clear();
    return list;
}

QVector<RemoteDisk::Entry> listHere(const QString &folder, QString *error)
{
    QVector<RemoteDisk::Entry> out;
    const QFileInfo info(folder);
    if (!info.isDir() || !info.isReadable()) {
        *error = info.exists() ? FileChooser::tr("You may not look into this folder.") : FileChooser::tr("There is no such folder.");
        return out;
    }
    QDirIterator all(folder, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
    while (all.hasNext()) {
        all.next();
        const QFileInfo one = all.fileInfo();
        out.append({all.fileName(), one.isDir(), one.isDir() ? 0 : one.size(), one.lastModified().toMSecsSinceEpoch(), one.isReadable(), one.isWritable(), one.isSymLink(), one.isHidden()});
    }
    return out;
}

QString above(const QString &folder)
{
    if (!RemoteDisk::isRemote(folder)) {
        QDir dir(folder);
        return dir.cdUp() ? dir.absolutePath() : folder;
    }
    const qsizetype colon = folder.indexOf(QLatin1Char(':'));
    const qsizetype slash = folder.lastIndexOf(QLatin1Char('/'));
    return slash <= colon + 1 ? folder.left(colon + 2) : folder.left(slash);
}

} // namespace

// ---- a folder ---------------------------------------------------------------------------------

void FolderModel::setEntries(const QVector<RemoteDisk::Entry> &entries)
{
    beginResetModel();
    m_all = entries;
    arrange();
    endResetModel();
}

void FolderModel::setFilter(const QStringList &patterns, bool files, bool hidden)
{
    beginResetModel();
    m_patterns = patterns;
    m_files = files;
    m_hidden = hidden;
    arrange();
    endResetModel();
}

void FolderModel::arrange()
{
    m_shown.clear();
    for (const RemoteDisk::Entry &one : std::as_const(m_all)) {
        if ((one.hidden || one.name.startsWith(QLatin1Char('.'))) && !m_hidden)
            continue;
        if (one.folder || m_patterns.isEmpty() || QDir::match(m_patterns, one.name))
            m_shown.append(one);
    }
    std::sort(m_shown.begin(), m_shown.end(), [this](const RemoteDisk::Entry &a, const RemoteDisk::Entry &b) {
        if (a.folder != b.folder)
            return a.folder;
        const bool up = m_order == Qt::AscendingOrder;
        if (m_column == Size && a.size != b.size)
            return up ? a.size < b.size : a.size > b.size;
        if (m_column == Changed && a.modified != b.modified)
            return up ? a.modified < b.modified : a.modified > b.modified;
        return up || m_column != Name ? NaturalOrder::less(a.name, b.name) : NaturalOrder::less(b.name, a.name);
    });
}

int FolderModel::rowOf(const QString &name) const
{
    for (qsizetype i = 0; i < m_shown.size(); ++i) {
        if (m_shown.at(i).name == name)
            return int(i);
    }
    return -1;
}

void FolderModel::sort(int column, Qt::SortOrder order)
{
    beginResetModel();
    m_column = column;
    m_order = order;
    arrange();
    endResetModel();
}

QVariant FolderModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return QVariant();
    return section == Name ? tr("Name") : section == Size ? tr("Size") : tr("Changed");
}

QVariant FolderModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_shown.size())
        return QVariant();
    const RemoteDisk::Entry &one = m_shown.at(index.row());
    if (role == Qt::DisplayRole) {
        if (index.column() == Name)
            return one.name;
        if (index.column() == Size)
            return one.folder ? QString() : QLocale().formattedDataSize(one.size, 1, QLocale::DataSizeSIFormat);
        return one.modified > 0 ? QLocale().toString(QDateTime::fromMSecsSinceEpoch(one.modified), QLocale::ShortFormat) : QString();
    }
    if (role == Qt::DecorationRole && index.column() == Name)
        return QApplication::style()->standardIcon(one.folder ? QStyle::SP_DirIcon : QStyle::SP_FileIcon);
    if (role == Qt::TextAlignmentRole && index.column() == Size)
        return int(Qt::AlignRight | Qt::AlignVCenter);
    if (role == Qt::ToolTipRole && !one.readable)
        return tr("Your account may not read this.");
    return QVariant();
}

Qt::ItemFlags FolderModel::flags(const QModelIndex &index) const
{
    if (!index.isValid())
        return Qt::NoItemFlags;
    const RemoteDisk::Entry &one = m_shown.at(index.row());
    // Where a folder is wanted the files are shown, so that one knows it again, and grey.
    return one.folder || m_files ? Qt::ItemIsEnabled | Qt::ItemIsSelectable : Qt::NoItemFlags;
}

// ---- in the place of QFileDialog ------------------------------------------------------------------

QString FileChooser::getExistingDirectory(QWidget *parent, const QString &caption, const QString &dir, QFileDialog::Options options)
{
    if (!hasOthers())
        return QFileDialog::getExistingDirectory(parent, caption, dir, options);
    FileChooser chooser(parent, caption, dir, QString(), Wanted::Folder);
    return chooser.exec() == QDialog::Accepted ? chooser.chosen().value(0) : QString();
}

QString FileChooser::getOpenFileName(QWidget *parent, const QString &caption, const QString &dir, const QString &filter, QString *selectedFilter)
{
    if (!hasOthers())
        return QFileDialog::getOpenFileName(parent, caption, dir, filter, selectedFilter);
    FileChooser chooser(parent, caption, dir, filter, Wanted::File);
    if (chooser.exec() != QDialog::Accepted)
        return QString();
    if (selectedFilter)
        *selectedFilter = chooser.chosenFilter();
    return chooser.chosen().value(0);
}

QStringList FileChooser::getOpenFileNames(QWidget *parent, const QString &caption, const QString &dir, const QString &filter, QString *selectedFilter)
{
    if (!hasOthers())
        return QFileDialog::getOpenFileNames(parent, caption, dir, filter, selectedFilter);
    FileChooser chooser(parent, caption, dir, filter, Wanted::Files);
    if (chooser.exec() != QDialog::Accepted)
        return {};
    if (selectedFilter)
        *selectedFilter = chooser.chosenFilter();
    return chooser.chosen();
}

QString FileChooser::getSaveFileName(QWidget *parent, const QString &caption, const QString &dir, const QString &filter, QString *selectedFilter)
{
    if (!hasOthers())
        return QFileDialog::getSaveFileName(parent, caption, dir, filter, selectedFilter);
    FileChooser chooser(parent, caption, dir, filter, Wanted::NewFile);
    if (chooser.exec() != QDialog::Accepted)
        return QString();
    if (selectedFilter)
        *selectedFilter = chooser.chosenFilter();
    return chooser.chosen().value(0);
}

bool FileChooser::runLong(QWidget *parent, const QString &title, const std::function<bool(const RemoteDisk::Progress &, QString *)> &work, QString *error)
{
    QProgressDialog dialog(title, tr("Cancel"), 0, 0, parent);
    dialog.setWindowTitle(title);
    dialog.setWindowModality(Qt::WindowModal);
    dialog.setMinimumDuration(400);
    dialog.setMinimumWidth(420);
    dialog.setAutoClose(false);
    dialog.setAutoReset(false);
    std::atomic_bool stop{false};
    connect(&dialog, &QProgressDialog::canceled, &dialog, [&dialog, &stop] {
        stop = true;
        // It hides itself then, and what was being done would go on unseen while the window
        // behind it can be used again.
        QMetaObject::invokeMethod(&dialog, [&dialog] {
            dialog.setLabelText(tr("Stopping ..."));
            if (auto *button = dialog.findChild<QPushButton *>())
                button->setEnabled(false);
            dialog.show();
        }, Qt::QueuedConnection);
    });
    bool ok = false;
    QString why;
    QEventLoop loop;
    const std::unique_ptr<QThread> thread(QThread::create([&] {
        ok = work([&](const QString &text, double share) {
            QMetaObject::invokeMethod(&dialog, [&dialog, &stop, text, share] {
                if (stop)
                    return;
                dialog.setLabelText(text);
                dialog.setRange(0, share < 0 ? 0 : 1000);
                dialog.setValue(int(share * 1000));
            }, Qt::QueuedConnection);
            return !stop.load();
        }, &why);
    }));
    connect(thread.get(), &QThread::finished, &loop, &QEventLoop::quit);
    dialog.setValue(0);
    thread->start();
    loop.exec();
    thread->wait();
    if (stop) {
        error->clear();     // who has cancelled needs no message, and wants nothing of it
        return false;
    }
    if (!ok)
        *error = why;
    return ok;
}

bool FileChooser::connectTo(QWidget *parent, const QString &path)
{
    const QString id = RemoteDisk::computerOf(path);
    RemoteLink *link = id.isEmpty() ? nullptr : WorkPlace::linkTo(id);
    if (id.isEmpty() || (link && link->state() == RemoteLink::State::Ready))
        return true;
    if (!link)
        return false;
    QString error;
    const QString name = link->computer().name;
    const QString title = tr("Connecting to %1 ...").arg(name);
    const bool ok = runLong(parent, title, [link, title](const RemoteDisk::Progress &progress, QString *why) {
        // Up to a minute, in which the attempt cannot be broken off. Whoever cancels does not
        // wait for it; it ends by itself, and a connection that comes of it is of use later.
        struct Attempt
        {
            RemoteAnswer answer;
            std::atomic_bool over{false};
        };
        const auto attempt = std::make_shared<Attempt>();
        QThreadPool::globalInstance()->start([link, attempt] {
            attempt->answer = link->call({{"op", "hello"}}, {}, 30000);
            attempt->over = true;
        });
        while (!attempt->over) {
            if (!progress(title, -1))
                return false;
            QThread::msleep(50);
        }
        *why = attempt->answer.error;
        return attempt->answer.ok;
    }, &error);
    if (!ok && !error.isEmpty())
        QMessageBox::warning(parent, tr("No Connection"), tr("%1 cannot be reached, and what you want to open lies there.\n\n%2").arg(name, error));
    return ok;
}

bool FileChooser::bringHere(QWidget *parent, const QString &path)
{
    if (!RemoteDisk::isRemote(path))
        return true;
    if (!connectTo(parent, path))
        return false;
    if (RemoteDisk::isKept(path))
        return true;
    const std::optional<RemoteDisk::Entry> entry = RemoteDisk::stat(path);
    QString error;
    const QString name = path.section(QLatin1Char('/'), -1), size = entry ? QLocale().formattedDataSize(entry->size, 1, QLocale::DataSizeSIFormat) : QString();
    const QString title = tr("Fetching %1 (%2) ...").arg(name, size);
    const double all = entry ? double(std::max<qint64>(1, entry->size)) : 0.0;
    const bool ok = runLong(parent, title, [path, title, all](const RemoteDisk::Progress &progress, QString *why) {
        return !RemoteDisk::fetch(path, why, [&](qint64 done) { return progress(title, all > 0.0 ? double(done) / all : -1.0); }).isEmpty();
    }, &error);
    if (!ok && !error.isEmpty())
        QMessageBox::warning(parent, tr("Open"), tr("%1 could not be fetched: %2").arg(name, error));
    return ok;
}

// ---- the window --------------------------------------------------------------------------------

FileChooser::FileChooser(QWidget *parent, const QString &caption, const QString &start, const QString &filter, Wanted wanted)
    : QDialog(parent)
    , m_wanted(wanted)
    , m_place(new QComboBox(this))
    , m_filter(new QComboBox(this))
    , m_goBack(new QToolButton(this))
    , m_goOn(new QToolButton(this))
    , m_goUp(new QToolButton(this))
    , m_again(new QToolButton(this))
    , m_new(new QToolButton(this))
    , m_path(new QLineEdit(this))
    , m_name(new QLineEdit(this))
    , m_shortcuts(new QListWidget(this))
    , m_view(new QTreeView(this))
    , m_model(new FolderModel(this))
    , m_state(new QLabel(this))
    , m_ok(new QPushButton(this))
    , m_system(new QPushButton(tr("System's Window..."), this))
{
    setObjectName(QStringLiteral("fileChooser"));
    setWindowTitle(caption.isEmpty() ? (wanted == Wanted::NewFile ? tr("Save") : tr("Open")) : caption);
    m_place->setObjectName(QStringLiteral("filePlace"));
    m_path->setObjectName(QStringLiteral("filePath"));
    m_name->setObjectName(QStringLiteral("fileName"));
    m_view->setObjectName(QStringLiteral("fileView"));
    m_ok->setObjectName(QStringLiteral("fileOk"));
    m_state->setObjectName(QStringLiteral("fileState"));
    m_place->setToolTip(tr("On which of your computers"));
    m_goBack->setIcon(style()->standardIcon(QStyle::SP_ArrowBack));
    m_goBack->setToolTip(tr("Back (Alt+Left)"));
    m_goOn->setIcon(style()->standardIcon(QStyle::SP_ArrowForward));
    m_goOn->setToolTip(tr("Forward (Alt+Right)"));
    m_goUp->setIcon(style()->standardIcon(QStyle::SP_FileDialogToParent));
    m_goUp->setToolTip(tr("Up (Alt+Up)"));
    m_again->setIcon(style()->standardIcon(QStyle::SP_BrowserReload));
    m_again->setToolTip(tr("Look again (F5)"));
    m_new->setText(tr("New Folder"));
    m_path->setToolTip(tr("The folder. Type another one and press Enter."));

    const QString ownAddress = ComputerFacts::address();
    m_place->addItem(ownAddress.isEmpty() ? tr("This computer, %1").arg(ComputerFacts::name()) : tr("This computer, %1 (%2)").arg(ComputerFacts::name(), ownAddress), QString());
    for (const RemoteComputer &one : RemoteComputers::all()) {
        if (one.isSetUp())
            m_place->addItem(QStringLiteral("%1 (%2)").arg(one.name, one.host), one.id);
    }

    m_view->setModel(m_model);
    m_view->setRootIsDecorated(false);
    m_view->setUniformRowHeights(true);
    m_view->setAlternatingRowColors(true);
    m_view->setSortingEnabled(true);
    m_view->sortByColumn(FolderModel::Name, Qt::AscendingOrder);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->header()->setStretchLastSection(false);
    m_view->header()->setSectionResizeMode(FolderModel::Name, QHeaderView::Stretch);
    m_view->header()->setSectionResizeMode(FolderModel::Size, QHeaderView::ResizeToContents);
    m_view->header()->setSectionResizeMode(FolderModel::Changed, QHeaderView::ResizeToContents);
    m_shortcuts->setMaximumWidth(230);
    m_state->setWordWrap(true);

    auto *top = new QHBoxLayout;
    top->addWidget(m_place);
    top->addWidget(m_goBack);
    top->addWidget(m_goOn);
    top->addWidget(m_goUp);
    top->addWidget(m_path, 1);
    top->addWidget(m_again);
    top->addWidget(m_new);
    auto *splitter = new QSplitter(this);
    splitter->addWidget(m_shortcuts);
    splitter->addWidget(m_view);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 4);
    splitter->setChildrenCollapsible(false);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_ok->setText(wanted == Wanted::NewFile ? tr("Save") : wanted == Wanted::Folder ? tr("Choose This Folder") : tr("Open"));
    m_ok->setDefault(true);
    buttons->addButton(m_ok, QDialogButtonBox::AcceptRole);
    buttons->addButton(m_system, QDialogButtonBox::ResetRole);
    auto *names = new QHBoxLayout;
    auto *nameLabel = new QLabel(wanted == Wanted::Folder ? tr("Folder:") : tr("Name:"), this);
    names->addWidget(nameLabel);
    names->addWidget(m_name, 3);
    names->addWidget(m_filter, 2);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addWidget(splitter, 1);
    layout->addLayout(names);
    layout->addWidget(m_state);
    layout->addWidget(buttons);
    m_filter->addItems(filter.split(QStringLiteral(";;"), Qt::SkipEmptyParts));
    m_filter->setVisible(m_filter->count() > 0 && wanted != Wanted::Folder);
    resize(QSettings().value(QStringLiteral("fileChooser/size"), QSize(940, 600)).toSize());
    for (QPushButton *button : findChildren<QPushButton *>())
        button->setAutoDefault(button == m_ok);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_ok, &QPushButton::clicked, this, &FileChooser::accept);
    connect(m_place, &QComboBox::activated, this, &FileChooser::changePlace);
    connect(m_filter, &QComboBox::currentIndexChanged, this, &FileChooser::applyFilter);
    connect(m_goBack, &QToolButton::clicked, this, [this] {
        if (m_back.isEmpty())
            return;
        m_forward << m_folder;
        enter(m_back.takeLast(), false);
    });
    connect(m_goOn, &QToolButton::clicked, this, [this] {
        if (m_forward.isEmpty())
            return;
        m_back << m_folder;
        enter(m_forward.takeLast(), false);
    });
    connect(m_goUp, &QToolButton::clicked, this, [this] {
        const QString up = above(m_folder);
        if (up == m_folder)
            return;
        m_selectAfter = m_folder.section(QLatin1Char('/'), -1);
        enter(up);
    });
    connect(m_again, &QToolButton::clicked, this, [this] {
        RemoteDisk::forget(m_folder);
        enter(m_folder, false);
    });
    connect(m_new, &QToolButton::clicked, this, &FileChooser::makeFolder);
    connect(m_path, &QLineEdit::returnPressed, this, [this] {
        const QString typed = QDir::fromNativeSeparators(m_path->text().trimmed());
        const QString id = m_place->currentData().toString();
        // A path of the other computer as it is written there.
        enter(id.isEmpty() || RemoteDisk::isRemote(typed) ? typed : RemoteDisk::pathFor(id, typed));
    });
    connect(m_shortcuts, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) { enter(item->data(Qt::UserRole).toString()); });
    connect(m_shortcuts, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) { enter(item->data(Qt::UserRole).toString()); });
    connect(m_view, &QTreeView::doubleClicked, this, [this](const QModelIndex &index) {
        const RemoteDisk::Entry entry = m_model->entryAt(index.row());
        if (entry.folder)
            enter(under(entry.name));
        else if (m_model->flags(index) & Qt::ItemIsEnabled)
            accept();
    });
    connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this, &FileChooser::onSelection);
    connect(m_view, &QTreeView::customContextMenuRequested, this, &FileChooser::showMenu);
    connect(m_name, &QLineEdit::textChanged, this, &FileChooser::updateButtons);
    connect(m_system, &QPushButton::clicked, this, [this] {
        const QString filters = [this] {
            QStringList all;
            for (int i = 0; i < m_filter->count(); ++i)
                all << m_filter->itemText(i);
            return all.join(QStringLiteral(";;"));
        }();
        QStringList got;
        if (m_wanted == Wanted::Folder)
            got << QFileDialog::getExistingDirectory(this, windowTitle(), m_folder);
        else if (m_wanted == Wanted::NewFile)
            got << QFileDialog::getSaveFileName(this, windowTitle(), typedPath(m_name->text().trimmed()), filters);
        else if (m_wanted == Wanted::File)
            got << QFileDialog::getOpenFileName(this, windowTitle(), m_folder, filters);
        else
            got = QFileDialog::getOpenFileNames(this, windowTitle(), m_folder, filters);
        got.removeAll(QString());
        if (got.isEmpty())
            return;
        m_chosen = got;
        QDialog::accept();
    });
    const auto key = [this](const QKeySequence &keys, QWidget *where, const std::function<void()> &work) { connect(new QShortcut(keys, where, nullptr, nullptr, Qt::WidgetWithChildrenShortcut), &QShortcut::activated, this, work); };
    key(QKeySequence(Qt::ALT | Qt::Key_Left), this, [this] { m_goBack->click(); });
    key(QKeySequence(Qt::ALT | Qt::Key_Right), this, [this] { m_goOn->click(); });
    key(QKeySequence(Qt::ALT | Qt::Key_Up), this, [this] { m_goUp->click(); });
    key(QKeySequence(Qt::Key_F5), this, [this] { m_again->click(); });
    key(QKeySequence(Qt::Key_F2), m_view, [this] { renameOne(); });
    key(QKeySequence(Qt::Key_Delete), m_view, [this] { removeSome(); });
    key(QKeySequence::Copy, m_view, [this] { s_copied = selected(); updateButtons(); });
    key(QKeySequence::Paste, m_view, [this] { putDown(); });

    // Where to begin: the folder of what was given, with its name.
    QString folder = start.isEmpty() ? QDir::homePath() : QDir::fromNativeSeparators(start);
    if (!RemoteDisk::isRemote(folder))
        folder = QFileInfo(folder).absoluteFilePath();
    const bool isFolder = wanted == Wanted::Folder || (!RemoteDisk::isRemote(folder) && QFileInfo(folder).isDir());
    if (!isFolder && !folder.endsWith(QLatin1Char('/'))) {
        const QString name = folder.section(QLatin1Char('/'), -1);
        // On another computer it is not known yet whether that is a folder; a name with an
        // ending is taken for a file.
        if (!RemoteDisk::isRemote(folder) || wanted == Wanted::NewFile || name.contains(QLatin1Char('.'))) {
            if (wanted == Wanted::NewFile)
                m_name->setText(name);
            else
                m_selectAfter = name;
            folder = above(folder);
        }
    }
    // One that is not there (any more): the next one above that is.
    while (!RemoteDisk::isRemote(folder) && !QFileInfo(folder).isDir() && above(folder) != folder)
        folder = above(folder);
    applyFilter();
    enter(folder, false);
    Theme::applyWindowChrome(this);
}

FileChooser::~FileChooser()
{
    ++m_asked;
    QSettings().setValue(QStringLiteral("fileChooser/size"), size());
}

QString FileChooser::chosenFilter() const
{
    return m_filter->currentText();
}

QString FileChooser::under(const QString &name) const
{
    return m_folder.endsWith(QLatin1Char('/')) ? m_folder + name : m_folder + QLatin1Char('/') + name;
}

QString FileChooser::typedPath(const QString &typed) const
{
    const QString name = QDir::fromNativeSeparators(typed);
    if (RemoteDisk::isRemote(name))
        return name;
    if (!name.startsWith(QLatin1Char('/')) && !QDir::isAbsolutePath(name))
        return under(name);
    const QString id = m_place->currentData().toString();
    return id.isEmpty() ? QDir::cleanPath(name) : RemoteDisk::pathFor(id, name);
}

void FileChooser::changePlace()
{
    const QString id = m_place->currentData().toString();
    const QString known = QSettings().value(QStringLiteral("fileChooser/last/%1").arg(id.isEmpty() ? QStringLiteral("here") : id)).toString();
    if (id.isEmpty()) {
        enter(QFileInfo(known).isDir() ? known : QDir::homePath());
        return;
    }
    if (!known.isEmpty()) {
        enter(RemoteDisk::pathFor(id, known));
        return;
    }
    // The first time: the home folder there, which it has to be asked for.
    const int asked = ++m_asked;
    m_loading = true;
    m_state->setStyleSheet(QString());
    m_state->setText(tr("Connecting to %1 ...").arg(m_place->currentText()));
    m_model->setEntries({});
    updateButtons();
    QPointer<FileChooser> self(this);
    QThread *thread = QThread::create([self, id, asked] {
        QString error;
        const QVector<RemoteDisk::Place> places = RemoteDisk::places(id, &error);
        QMetaObject::invokeMethod(qApp, [self, id, asked, places, error] {
            if (!self || self->m_asked != asked)
                return;
            if (places.isEmpty()) {
                self->m_loading = false;
                self->m_state->setStyleSheet(QStringLiteral("color: #f0b95a;"));
                self->m_state->setText(error);
                self->updateButtons();
                return;
            }
            self->enter(places.first().path);
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void FileChooser::fillPlaces()
{
    const QString id = RemoteDisk::computerOf(m_folder);
    if (m_shortcuts->property("computer").toString() == id && m_shortcuts->count() > 0)
        return;
    m_shortcuts->setProperty("computer", id);
    m_shortcuts->clear();
    const auto offer = [this](const QString &name, const QString &path, QStyle::StandardPixmap icon) {
        if (path.isEmpty())
            return;
        auto *item = new QListWidgetItem(style()->standardIcon(icon), name, m_shortcuts);
        item->setData(Qt::UserRole, path);
        item->setToolTip(RemoteDisk::shown(path));
    };
    const auto recents = [this, offer](const QString &computer) {
        for (const QString &one : QSettings().value(QStringLiteral("fileChooser/recent/%1").arg(computer.isEmpty() ? QStringLiteral("here") : computer)).toStringList())
            offer(one.section(QLatin1Char('/'), -1), computer.isEmpty() ? one : RemoteDisk::pathFor(computer, one), QStyle::SP_DirIcon);
    };
    const auto text = [](const QString &kind, const QString &path, const QString &name, double freeGb) {
        if (kind == QLatin1String("home"))
            return tr("Home");
        if (kind == QLatin1String("desktop"))
            return tr("Desktop");
        if (kind == QLatin1String("documents"))
            return tr("Documents");
        if (kind == QLatin1String("pictures"))
            return tr("Pictures");
        if (kind == QLatin1String("videos"))
            return tr("Videos");
        if (kind == QLatin1String("downloads"))
            return tr("Downloads");
        const QString disk = name.isEmpty() || name == path ? path : QStringLiteral("%1 (%2)").arg(name, path);
        return freeGb < 0 ? disk : tr("%1, %2 GB free").arg(disk).arg(freeGb, 0, 'f', 0);
    };
    if (id.isEmpty()) {
        const std::initializer_list<std::pair<const char *, QStandardPaths::StandardLocation>> own{
            {"home", QStandardPaths::HomeLocation}, {"desktop", QStandardPaths::DesktopLocation}, {"documents", QStandardPaths::DocumentsLocation},
            {"pictures", QStandardPaths::PicturesLocation}, {"videos", QStandardPaths::MoviesLocation}, {"downloads", QStandardPaths::DownloadLocation}};
        for (const auto &[kind, place] : own)
            offer(text(QLatin1String(kind), {}, {}, -1), QStandardPaths::writableLocation(place), QStyle::SP_DirIcon);
        for (const QStorageInfo &disk : QStorageInfo::mountedVolumes()) {
            if (disk.isReady() && disk.bytesTotal() > (100ll << 20))
                offer(text({}, QDir::toNativeSeparators(disk.rootPath()), disk.displayName(), double(disk.bytesAvailable()) / 1e9), disk.rootPath(), QStyle::SP_DriveHDIcon);
        }
        recents(id);
        return;
    }
    QPointer<FileChooser> self(this);
    QThread *thread = QThread::create([self, id, offer, recents, text] {
        const QVector<RemoteDisk::Place> places = RemoteDisk::places(id, nullptr);
        QMetaObject::invokeMethod(qApp, [self, id, places, offer, recents, text] {
            if (!self || self->m_shortcuts->property("computer").toString() != id)
                return;
            self->m_shortcuts->clear();
            for (const RemoteDisk::Place &one : places)
                offer(text(one.kind, RemoteDisk::nativeOf(one.path), one.name, one.freeGb), one.path, one.kind == QLatin1String("disk") ? QStyle::SP_DriveHDIcon : QStyle::SP_DirIcon);
            recents(id);
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void FileChooser::enter(const QString &folder, bool remember)
{
    const bool remote = RemoteDisk::isRemote(folder);
    const int asked = ++m_asked;
    m_loading = true;
    if (remember && !m_folder.isEmpty() && m_folder != folder) {
        m_back << m_folder;
        m_forward.clear();
    }
    m_place->setCurrentIndex(std::max(0, m_place->findData(RemoteDisk::computerOf(folder))));
    m_state->setStyleSheet(QString());
    const RemoteLink *link = remote ? WorkPlace::linkTo(RemoteDisk::computerOf(folder)) : nullptr;
    m_state->setText(link && link->state() != RemoteLink::State::Ready ? tr("Connecting to %1 ...").arg(link->computer().name) : QString());
    // On a thread for both: a disk that sleeps or a network drive takes seconds, too.
    QPointer<FileChooser> self(this);
    QThread *thread = QThread::create([self, folder, remote, asked] {
        QString error;
        std::optional<QVector<RemoteDisk::Entry>> entries;
        if (remote) {
            entries = RemoteDisk::list(folder, &error, true);
        } else {
            const QVector<RemoteDisk::Entry> here = listHere(folder, &error);
            if (error.isEmpty())
                entries = here;
        }
        QMetaObject::invokeMethod(qApp, [self, asked, folder, entries, error] {
            if (self)
                self->take(asked, folder, entries, error);
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
    updateButtons();
}

void FileChooser::take(int asked, const QString &folder, const std::optional<QVector<RemoteDisk::Entry>> &entries, const QString &error)
{
    if (asked != m_asked)
        return;     // another one was entered since
    m_loading = false;
    if (!entries) {
        m_state->setStyleSheet(QStringLiteral("color: #f0b95a;"));
        m_state->setText(error);
        if (m_folder.isEmpty())
            m_folder = folder;
        m_path->setText(RemoteDisk::isRemote(m_folder) ? RemoteDisk::nativeOf(m_folder) : QDir::toNativeSeparators(m_folder));
        updateButtons();
        return;
    }
    m_folder = folder;
    m_path->setText(RemoteDisk::isRemote(folder) ? RemoteDisk::nativeOf(folder) : QDir::toNativeSeparators(folder));
    m_state->clear();
    m_model->setEntries(*entries);
    fillPlaces();
    const QString id = RemoteDisk::computerOf(folder);
    QSettings().setValue(QStringLiteral("fileChooser/last/%1").arg(id.isEmpty() ? QStringLiteral("here") : id), RemoteDisk::nativeOf(folder));
    if (m_wanted == Wanted::Folder)
        m_name->clear();
    if (const int row = m_selectAfter.isEmpty() ? -1 : m_model->rowOf(m_selectAfter); row >= 0) {
        m_view->setCurrentIndex(m_model->index(row, 0));
        m_view->scrollTo(m_model->index(row, 0), QAbstractItemView::PositionAtCenter);
    }
    m_selectAfter.clear();
    updateButtons();
}

void FileChooser::applyFilter()
{
    m_model->setFilter(patternsIn(m_filter->currentText()), m_wanted != Wanted::Folder, QSettings().value(QStringLiteral("fileChooser/hidden")).toBool());
}

QStringList FileChooser::selected() const
{
    QStringList list;
    for (const QModelIndex &index : m_view->selectionModel()->selectedRows())
        list << under(m_model->entryAt(index.row()).name);
    return list;
}

void FileChooser::onSelection()
{
    QStringList names;
    for (const QModelIndex &index : m_view->selectionModel()->selectedRows()) {
        const RemoteDisk::Entry &entry = m_model->entryAt(index.row());
        if (m_wanted == Wanted::Folder ? entry.folder : !entry.folder)
            names << entry.name;
    }
    if (names.isEmpty()) {
        if (m_wanted == Wanted::Folder)
            m_name->clear();
    } else if (names.size() == 1 || m_wanted != Wanted::Files) {
        m_name->setText(names.first());
    } else {
        // Several in quotes, as everybody knows it from other programs.
        for (QString &one : names)
            one = QLatin1Char('"') + one + QLatin1Char('"');
        m_name->setText(names.join(QLatin1Char(' ')));
    }
    updateButtons();
}

void FileChooser::updateButtons()
{
    m_goBack->setEnabled(!m_back.isEmpty());
    m_goOn->setEnabled(!m_forward.isEmpty());
    m_goUp->setEnabled(!m_folder.isEmpty() && above(m_folder) != m_folder);
    m_system->setVisible(!RemoteDisk::isRemote(m_folder));
    // Not while a folder is being read. Enter in the field for the path reads the one that was
    // typed and is then passed on to this button, which would take the folder before it.
    m_ok->setEnabled(!m_loading && (m_wanted == Wanted::Folder ? !m_folder.isEmpty() : !m_name->text().trimmed().isEmpty()));
    if (m_wanted == Wanted::Folder) {
        // Of a whole path, the folder itself says enough.
        const QString typed = m_name->text().trimmed();
        const QString last = QDir::fromNativeSeparators(typed).section(QLatin1Char('/'), -1, -1, QString::SectionSkipEmpty);
        m_ok->setText(typed.isEmpty() ? tr("Choose This Folder") : tr("Choose \"%1\"").arg((last.isEmpty() ? typed : last).left(30)));
    }
}

// The list of a folder there is remembered for a while; one made or mounted since then is not in it.
static bool isThere(const QString &path, bool folder)
{
    const auto look = [&] { const QFileInfo info(path); return folder ? info.isDir() : info.exists(); };
    if (look())
        return true;
    if (!RemoteDisk::isRemote(path))
        return false;
    RemoteDisk::forget(path);
    return look();
}

void FileChooser::accept()
{
    if (m_loading)
        return;     // see updateButtons()
    const QString typed = QDir::fromNativeSeparators(m_name->text().trimmed());
    const auto finish = [this](const QStringList &paths) {
        m_chosen = paths;
        // The folders used last are offered again.
        const QString folder = m_wanted == Wanted::Folder ? paths.first() : above(paths.first());
        const QString id = RemoteDisk::computerOf(folder);
        const QString key = QStringLiteral("fileChooser/recent/%1").arg(id.isEmpty() ? QStringLiteral("here") : id);
        QStringList recent = QSettings().value(key).toStringList();
        recent.removeAll(RemoteDisk::nativeOf(folder));
        recent.prepend(RemoteDisk::nativeOf(folder));
        QSettings().setValue(key, recent.mid(0, 8));
        QDialog::accept();
    };
    if (m_wanted == Wanted::Folder) {
        const QString path = typed.isEmpty() ? m_folder : typedPath(typed);
        if (!typed.isEmpty() && !isThere(path, true)) {
            m_state->setStyleSheet(QStringLiteral("color: #f0b95a;"));
            m_state->setText(tr("There is no folder %1.").arg(typed));
            return;
        }
        finish({path});
        return;
    }
    if (typed.isEmpty())
        return;
    // Enter on a marked folder goes into it, whatever is wanted.
    static const QRegularExpression quoted(QStringLiteral("\"([^\"]+)\""));
    QStringList names;
    if (m_wanted == Wanted::Files && typed.startsWith(QLatin1Char('"'))) {
        for (auto it = quoted.globalMatch(typed); it.hasNext();)
            names << it.next().captured(1);
    } else {
        names << typed;
    }
    QStringList paths;
    for (const QString &name : std::as_const(names))
        paths << typedPath(name);
    if (paths.size() == 1 && QFileInfo(paths.first()).isDir()) {
        enter(paths.first());
        m_name->clear();
        return;
    }
    if (m_wanted == Wanted::NewFile) {
        QString path = paths.first();
        // "labels" becomes "labels.json" where that is what is being saved.
        const QStringList patterns = patternsIn(m_filter->currentText());
        if (QFileInfo(path.section(QLatin1Char('/'), -1)).suffix().isEmpty() && !patterns.isEmpty() && patterns.first().startsWith(QLatin1String("*.")))
            path += patterns.first().mid(1);
        if (QFileInfo::exists(path)
            && QMessageBox::question(this, windowTitle(), tr("%1 is there already. Replace it?").arg(RemoteDisk::shown(path))) != QMessageBox::Yes)
            return;
        finish({path});
        return;
    }
    for (const QString &path : std::as_const(paths)) {
        if (!isThere(path, false)) {
            m_state->setStyleSheet(QStringLiteral("color: #f0b95a;"));
            m_state->setText(tr("There is no file %1.").arg(RemoteDisk::shown(path)));
            return;
        }
    }
    finish(paths);
}

// ---- changing something ---------------------------------------------------------------------------

void FileChooser::showMenu(const QPoint &at)
{
    const QStringList marked = selected();
    QMenu menu(this);
    const auto offer = [&menu, this](const QString &text, const QKeySequence &keys, bool enabled, void (FileChooser::*work)()) {
        QAction *action = menu.addAction(text);
        // Shown only: the keys themselves belong to the list.
        action->setText(keys.isEmpty() ? text : text + QLatin1Char('\t') + keys.toString(QKeySequence::NativeText));
        action->setEnabled(enabled);
        connect(action, &QAction::triggered, this, work);
        return action;
    };
    QAction *copy = menu.addAction(tr("Copy") + QLatin1Char('\t') + QKeySequence(QKeySequence::Copy).toString(QKeySequence::NativeText));
    copy->setEnabled(!marked.isEmpty());
    connect(copy, &QAction::triggered, this, [marked] { s_copied = marked; });
    const QString from = s_copied.isEmpty() ? QString() : RemoteDisk::computerOf(s_copied.first());
    const QString name = from.isEmpty() ? ComputerFacts::name() : RemoteComputers::byId(from).name;
    offer(s_copied.isEmpty() ? tr("Put Down Here") : from == RemoteDisk::computerOf(m_folder) ? tr("Put Down Here (%n)", nullptr, int(s_copied.size())) : tr("Put Down Here (%n from %1)", nullptr, int(s_copied.size())).arg(name),
          QKeySequence(QKeySequence::Paste), !s_copied.isEmpty(), &FileChooser::putDown);
    menu.addSeparator();
    offer(tr("Rename..."), QKeySequence(Qt::Key_F2), marked.size() == 1, &FileChooser::renameOne);
    offer(tr("Delete..."), QKeySequence(Qt::Key_Delete), !marked.isEmpty(), &FileChooser::removeSome);
    offer(tr("New Folder..."), QKeySequence(), true, &FileChooser::makeFolder);
    menu.addSeparator();
    QAction *path = menu.addAction(tr("Copy Its Path as Text"));
    connect(path, &QAction::triggered, this, [this, marked] { QApplication::clipboard()->setText(RemoteDisk::nativeOf(marked.isEmpty() ? m_folder : marked.first())); });
    QAction *hidden = menu.addAction(tr("Show Hidden Files"));
    hidden->setCheckable(true);
    hidden->setChecked(QSettings().value(QStringLiteral("fileChooser/hidden")).toBool());
    connect(hidden, &QAction::triggered, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("fileChooser/hidden"), on);
        applyFilter();
    });
    menu.exec(m_view->viewport()->mapToGlobal(at));
}

void FileChooser::makeFolder()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("New Folder"), tr("Name of the folder in %1:").arg(RemoteDisk::shown(m_folder)), QLineEdit::Normal, tr("New folder"), &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    QString error;
    const QString path = under(name);
    if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')))
        error = tr("A name has no slash in it.");
    else if (RemoteDisk::isRemote(path))
        RemoteDisk::makeFolder(path, false, &error);
    else if (!QDir().mkdir(path))
        error = QFileInfo::exists(path) ? tr("There is a %1 already.").arg(name) : tr("The folder could not be made. You may not be allowed to write here.");
    if (!error.isEmpty()) {
        QMessageBox::warning(this, tr("New Folder"), error);
        return;
    }
    m_selectAfter = name;
    enter(m_folder, false);
}

void FileChooser::renameOne()
{
    const QStringList marked = selected();
    if (marked.size() != 1)
        return;
    const QString old = marked.first().section(QLatin1Char('/'), -1);
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Rename"), tr("New name of %1:").arg(old), QLineEdit::Normal, old, &ok).trimmed();
    if (!ok || name.isEmpty() || name == old)
        return;
    QString error;
    const QString path = under(name);
    if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')))
        error = tr("A name has no slash in it.");
    else if (RemoteDisk::isRemote(path))
        RemoteDisk::rename(marked.first(), path, &error);
    else if (QFileInfo::exists(path) && !HelperDisk::isSame(marked.first(), path))
        error = tr("There is a %1 already.").arg(name);
    else if (!QDir().rename(marked.first(), path))
        error = tr("It could not be renamed. Another program may use it, or you may not be allowed to.");
    if (!error.isEmpty()) {
        QMessageBox::warning(this, tr("Rename"), error);
        return;
    }
    m_selectAfter = name;
    enter(m_folder, false);
}

void FileChooser::removeSome()
{
    const QStringList marked = selected();
    if (marked.isEmpty())
        return;
    const QString id = RemoteDisk::computerOf(m_folder);
    const QString where = id.isEmpty() ? tr("this computer") : RemoteComputers::byId(id).name;
    const QString what = marked.size() == 1 ? marked.first().section(QLatin1Char('/'), -1) : tr("these %n files and folders", nullptr, int(marked.size()));
    if (QMessageBox::question(this, tr("Delete"), tr("Put %1 into the bin of %2? Folders go with everything in them.").arg(what, where), QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    QStringList left;
    QString error;
    const auto removeAll = [](const QStringList &paths, bool bin, QStringList *left) {
        return [paths, bin, left](const RemoteDisk::Progress &progress, QString *why) {
            for (qsizetype i = 0; i < paths.size(); ++i) {
                if (!progress(paths.at(i).section(QLatin1Char('/'), -1), double(i) / double(paths.size())))
                    return true;
                QString problem;
                const QString &path = paths.at(i);
                // The home folder and whole disks are nothing to be deleted in passing.
                if (!RemoteDisk::isRemote(path) && HelperDisk::isProtected(path, bin)) {
                    *why = tr("%1 is not deleted from here.").arg(QDir::toNativeSeparators(path));
                    continue;
                }
                const bool gone = RemoteDisk::isRemote(path) ? RemoteDisk::remove(path, bin, true, &problem)
                                  : bin                      ? QFile::moveToTrash(path)
                                                             : HelperDisk::removeAll(path);
                if (gone)
                    continue;
                if (bin && (problem.isEmpty() || problem.startsWith(QLatin1String("bin:"))))
                    left->append(path);
                else if (why->isEmpty())
                    *why = problem.isEmpty() ? tr("%1 could not be deleted.").arg(path) : problem;
            }
            return why->isEmpty();
        };
    };
    runLong(this, tr("Deleting ..."), removeAll(marked, true, &left), &error);
    if (!left.isEmpty()
        && QMessageBox::warning(this, tr("Delete"), tr("%n of them cannot be put into a bin on %1. Delete them for good? This cannot be undone.", nullptr, int(left.size())).arg(where), QMessageBox::Yes | QMessageBox::Cancel,
                                QMessageBox::Cancel) == QMessageBox::Yes) {
        QStringList none;
        runLong(this, tr("Deleting ..."), removeAll(left, false, &none), &error);
    }
    if (!error.isEmpty())
        QMessageBox::warning(this, tr("Delete"), error);
    RemoteDisk::forget(m_folder);
    enter(m_folder, false);
}

void FileChooser::putDown()
{
    if (s_copied.isEmpty() || m_folder.isEmpty())
        return;
    QString error;
    const QStringList from = s_copied;
    const QString folder = m_folder;
    int answer = 0;       // of the question about names that are there already
    const bool ok = runLong(this, tr("Copying ..."), [&](const RemoteDisk::Progress &progress, QString *why) {
        return RemoteDisk::copyInto(from, folder, [&](const QString &name) {
            if (answer != QMessageBox::YesToAll && answer != QMessageBox::NoToAll) {
                QMetaObject::invokeMethod(this, [&] {
                    answer = QMessageBox::question(this, tr("Copy"), tr("%1 is there already. Replace it? In a folder, only files of the same name are replaced.").arg(name),
                                                   QMessageBox::Yes | QMessageBox::No | QMessageBox::YesToAll | QMessageBox::NoToAll, QMessageBox::No);
                }, Qt::BlockingQueuedConnection);
            }
            return answer == QMessageBox::Yes || answer == QMessageBox::YesToAll;
        }, progress, why);
    }, &error);
    if (!ok && !error.isEmpty())
        QMessageBox::warning(this, tr("Copy"), error);
    m_selectAfter = from.first().section(QLatin1Char('/'), -1);
    RemoteDisk::forget(m_folder);
    enter(m_folder, false);
}
