#include "agentsdialog.h"

#include "../mcp/mcpaccess.h"
#include "../mcp/mcphost.h"
#include "recentpaths.h"
#include "theme.h"
#include "filechooser.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace {

const QString kClaudeCode = QStringLiteral("Claude Code");
const QString kClaudeDesktop = QStringLiteral("Claude Desktop");
const QString kCursor = QStringLiteral("Cursor");
const QString kVsCode = QStringLiteral("VS Code");
const QString kNoWindow = QStringLiteral("Without a window (batch jobs)");
const QString kOtherPc = QStringLiteral("Another PC, or any other agent");

QLabel *note(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setStyleSheet(QStringLiteral("color: %1;").arg(Theme::Color::muted().name()));
    return label;
}

} // namespace

AgentsDialog::AgentsDialog(McpHost *host, QWidget *parent)
    : QDialog(parent)
    , m_host(host)
    , m_enabled(new QCheckBox(tr("Let agents use PicAnnotate"), this))
    , m_status(new QLabel(this))
    , m_folders(new QListWidget(this))
    , m_removeFolder(new QPushButton(tr("Remove"), this))
    , m_agent(new QComboBox(this))
    , m_how(note(QString(), this))
    , m_text(new QPlainTextEdit(this))
    , m_network(new QCheckBox(tr("Accept agents on other PCs"), this))
    , m_networkNote(note(QString(), this))
    , m_port(new QSpinBox(this))
    , m_key(new QLineEdit(this))
{
    setWindowTitle(tr("Agents (MCP)"));
    setMinimumWidth(620);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(note(tr("An AI agent such as Claude can open images, draw and check labels, run models and "
                              "export datasets here, through the Model Context Protocol. What it does shows in this "
                              "window, and Undo takes it back. It does not ask before each step."), this));
    layout->addWidget(m_enabled);
    m_status->setWordWrap(true);
    layout->addWidget(m_status);

    auto *folderBox = new QGroupBox(tr("Allowed folders"), this);
    auto *folderLayout = new QVBoxLayout(folderBox);
    folderLayout->addWidget(note(tr("Agents can only open, save and export inside these folders."), this));
    m_folders->setMaximumHeight(96);
    m_folders->setObjectName(QStringLiteral("agentFolders"));
    folderLayout->addWidget(m_folders);
    auto *folderButtons = new QHBoxLayout;
    auto *addButton = new QPushButton(tr("Add folder..."), this);
    folderButtons->addWidget(addButton);
    folderButtons->addWidget(m_removeFolder);
    folderButtons->addStretch(1);
    folderLayout->addLayout(folderButtons);
    layout->addWidget(folderBox);

    auto *connectBox = new QGroupBox(tr("Connect an agent"), this);
    auto *connectLayout = new QVBoxLayout(connectBox);
    m_agent->addItems(agents());
    connectLayout->addWidget(m_agent);
    connectLayout->addWidget(m_how);
    m_text->setReadOnly(true);
    m_text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_text->setMaximumHeight(130);
    connectLayout->addWidget(m_text);
    auto *copy = new QPushButton(tr("Copy"), this);
    connectLayout->addWidget(copy, 0, Qt::AlignLeft);
    layout->addWidget(connectBox);

    auto *networkBox = new QGroupBox(tr("Address and key"), this);
    auto *form = new QFormLayout(networkBox);
    form->addRow(m_network);
    form->addRow(m_networkNote);
    m_port->setRange(1024, 65535);
    form->addRow(tr("Port:"), m_port);
    m_key->setReadOnly(true);
    m_key->setEchoMode(QLineEdit::Password);
    auto *keyRow = new QHBoxLayout;
    keyRow->addWidget(m_key, 1);
    auto *copyKey = new QPushButton(tr("Copy key"), this);
    auto *newKey = new QPushButton(tr("New key"), this);
    newKey->setToolTip(tr("Agents using the old key can no longer connect."));
    keyRow->addWidget(copyKey);
    keyRow->addWidget(newKey);
    form->addRow(tr("Access key:"), keyRow);
    layout->addWidget(networkBox);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    m_enabled->setChecked(McpAccess::enabled());
    m_network->setChecked(McpAccess::networkAccess());
    m_port->setValue(McpAccess::port());
    m_folders->addItems(McpAccess::allowedFolders());

    connect(m_enabled, &QCheckBox::toggled, this, &AgentsDialog::applyNow);
    connect(m_network, &QCheckBox::toggled, this, &AgentsDialog::applyNow);
    connect(m_port, &QSpinBox::editingFinished, this, [this] {
        if (m_port->value() != McpAccess::port())
            applyNow();
    });
    connect(addButton, &QPushButton::clicked, this, &AgentsDialog::addFolder);
    connect(m_removeFolder, &QPushButton::clicked, this, &AgentsDialog::removeFolder);
    connect(m_folders, &QListWidget::itemSelectionChanged, this, [this] {
        m_removeFolder->setEnabled(!m_folders->selectedItems().isEmpty());
    });
    connect(m_agent, &QComboBox::currentIndexChanged, this, &AgentsDialog::refreshConnect);
    connect(copy, &QPushButton::clicked, this, [this] {
        QApplication::clipboard()->setText(connectText(m_agent->currentText(), m_host, true));
    });
    connect(copyKey, &QPushButton::clicked, this, [] { QApplication::clipboard()->setText(McpAccess::key()); });
    connect(newKey, &QPushButton::clicked, this, [this] {
        McpAccess::newKey();
        refresh();
    });
    connect(m_host, &McpHost::changed, this, &AgentsDialog::refresh);
    m_removeFolder->setEnabled(false);
    refresh();
}

QStringList AgentsDialog::agents()
{
    return {kClaudeCode, kClaudeDesktop, kCursor, kVsCode, kNoWindow, kOtherPc};
}

QString AgentsDialog::connectText(const QString &agent, const McpHost *host, bool showKey)
{
    // An AppImage runs from a folder that is gone afterwards, and says where it is itself.
    const QString image = qEnvironmentVariable("APPIMAGE");
    const QString exe = QDir::toNativeSeparators(image.isEmpty() ? QCoreApplication::applicationFilePath() : image);
    const auto config = [&exe](const QString &root, const QString &mode, bool withType) {
        QJsonObject server{{QStringLiteral("command"), exe}, {QStringLiteral("args"), QJsonArray{mode}}};
        if (withType)
            server.insert(QStringLiteral("type"), QStringLiteral("stdio"));
        return QString::fromUtf8(QJsonDocument(QJsonObject{{root, QJsonObject{{QStringLiteral("picannotate"), server}}}})
                                     .toJson(QJsonDocument::Indented)).trimmed();
    };
    if (agent == kClaudeCode)
        return QStringLiteral("claude mcp add --scope user picannotate -- \"%1\" --mcp-stdio").arg(exe);
    if (agent == kClaudeDesktop || agent == kCursor)
        return config(QStringLiteral("mcpServers"), QStringLiteral("--mcp-stdio"), false);
    if (agent == kVsCode)
        return config(QStringLiteral("servers"), QStringLiteral("--mcp-stdio"), true);
    if (agent == kNoWindow)
        return config(QStringLiteral("mcpServers"), QStringLiteral("--mcp-headless"), false);
    const QStringList addresses = McpAccess::networkAccess() ? host->networkAddresses() : QStringList();
    return QStringLiteral("Address: %1\nHeader:  Authorization: Bearer %2")
        .arg(addresses.isEmpty() ? host->address() : addresses.join(QStringLiteral("\n     or: ")),
             showKey ? McpAccess::key() : QStringLiteral("<access key>"));
}

void AgentsDialog::refreshConnect()
{
    const QString agent = m_agent->currentText();
    m_how->setText(
        agent == kClaudeCode ? tr("Run this once in a terminal. It works in every project.")
        : agent == kClaudeDesktop ? tr("In Claude Desktop, open Settings > Developer > Edit Config, add this, and restart Claude.")
        : agent == kCursor ? tr("Save this as .cursor/mcp.json in your project, or in your home folder for every project.")
        : agent == kVsCode ? tr("Save this as .vscode/mcp.json in your project.")
        : agent == kNoWindow ? tr("Use this instead of the entries above when nobody needs to watch: the agent gets its own "
                                  "PicAnnotate with no window.")
                             : tr("For agents that connect to a web address (Streamable HTTP). Copy includes the key."));
    m_text->setPlainText(connectText(agent, m_host, false));
}

void AgentsDialog::refresh()
{
    const bool on = McpAccess::enabled();
    if (!on)
        m_status->setText(tr("Off. No agent can connect."));
    else if (!m_host->problem().isEmpty())
        m_status->setText(tr("On, but: %1").arg(m_host->problem()));
    else if (m_folders->count() == 0)
        m_status->setText(tr("On, but agents cannot open anything until you add a folder below."));
    else
        m_status->setText(tr("On. Agents can connect."));
    m_networkNote->setText(tr("The connection is not encrypted: use it only on a network you trust. Windows may ask "
                              "whether to let PicAnnotate through its firewall."));
    m_networkNote->setVisible(McpAccess::networkAccess());
    m_key->setText(McpAccess::key());
    refreshConnect();
}

void AgentsDialog::applyNow()
{
    McpAccess::setEnabled(m_enabled->isChecked());
    McpAccess::setNetworkAccess(m_network->isChecked());
    McpAccess::setPort(quint16(m_port->value()));
    m_host->apply();
}

void AgentsDialog::storeFolders()
{
    QStringList folders;
    for (int i = 0; i < m_folders->count(); ++i)
        folders << m_folders->item(i)->text();
    McpAccess::setAllowedFolders(folders);
    refresh();
}

void AgentsDialog::addFolder()
{
    const QString picked = FileChooser::getExistingDirectory(this, tr("Folder agents may use"),
                                                             RecentPaths::dir(RecentPaths::Images));
    if (picked.isEmpty())
        return;
    // The whole drive would let an agent overwrite anything on it.
    if (QDir(picked).isRoot()
        && QMessageBox::question(this, tr("Agents (MCP)"),
                                 tr("Agents will be able to read and write everything on %1. Allow the whole drive?")
                                     .arg(QDir::toNativeSeparators(picked))) != QMessageBox::Yes)
        return;
    if (m_folders->findItems(picked, Qt::MatchFixedString).isEmpty())
        m_folders->addItem(picked);
    storeFolders();
}

void AgentsDialog::removeFolder()
{
    qDeleteAll(m_folders->selectedItems());
    storeFolders();
}
