#include "aiservicesdialog.h"

#include "../ai/keystore.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSplitter>
#include <QVBoxLayout>

#include <algorithm>

AiServicesDialog::AiServicesDialog(QWidget *parent)
    : QDialog(parent)
    , m_server(new ChatServer(this))
    , m_list(new QListWidget(this))
    , m_title(new QLabel(this))
    , m_about(new QLabel(this))
    , m_name(new QLineEdit(this))
    , m_url(new QLineEdit(this))
    , m_enabled(new QCheckBox(this))
    , m_agents(new QCheckBox(tr("AI agents may use it too"), this))
    , m_keyRow(new QWidget(this))
    , m_key(new QLineEdit(this))
    , m_saveKey(new QPushButton(tr("Save"), this))
    , m_deleteKey(new QPushButton(tr("Delete Key"), this))
    , m_keyState(new QLabel(this))
    , m_try(new QPushButton(tr("Try It"), this))
    , m_result(new QLabel(this))
    , m_remove(new QPushButton(tr("Remove Service"), this))
{
    setWindowTitle(tr("AI Services"));
    setObjectName(QStringLiteral("aiServicesDialog"));
    m_list->setObjectName(QStringLiteral("servicesList"));
    m_enabled->setObjectName(QStringLiteral("serviceEnabled"));
    m_key->setObjectName(QStringLiteral("serviceKey"));
    m_saveKey->setObjectName(QStringLiteral("serviceSaveKey"));
    m_try->setObjectName(QStringLiteral("serviceTry"));
    auto *intro = new QLabel(tr("Models that see images can write captions, answers and boxes, and check labels. They run on your own computers, or "
                                "at a service on the internet with a key of your own. Services on the internet are off until you switch one on, "
                                "and before every run the program says how many images go where."), this);
    intro->setWordWrap(true);
    m_title->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 13pt;"));
    m_about->setWordWrap(true);
    m_about->setTextFormat(Qt::RichText);
    m_about->setOpenExternalLinks(true);
    m_result->setWordWrap(true);
    m_keyState->setWordWrap(true);
    m_key->setEchoMode(QLineEdit::Password);
    m_agents->setToolTip(tr("Agents that work with this program may start runs with it, without the question before. Off unless you want that."));

    auto *key = new QHBoxLayout(m_keyRow);
    key->setContentsMargins(0, 0, 0, 0);
    key->addWidget(m_key, 1);
    key->addWidget(m_saveKey);
    key->addWidget(m_deleteKey);
    auto *form = new QFormLayout;
    form->addRow(tr("Name:"), m_name);
    form->addRow(tr("Address:"), m_url);
    form->addRow(tr("Key:"), m_keyRow);
    form->addRow(QString(), m_keyState);
    form->addRow(QString(), m_enabled);
    form->addRow(QString(), m_agents);
    auto *right = new QWidget(this);
    auto *layout = new QVBoxLayout(right);
    layout->setContentsMargins(8, 0, 0, 0);
    layout->addWidget(m_title);
    layout->addWidget(m_about);
    layout->addLayout(form);
    auto *actions = new QHBoxLayout;
    actions->addWidget(m_try);
    actions->addWidget(m_remove);
    actions->addStretch();
    layout->addLayout(actions);
    layout->addWidget(m_result);
    layout->addStretch();
    auto *left = new QWidget(this);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    auto *add = new QPushButton(tr("Add Another..."), this);
    leftLayout->addWidget(m_list, 1);
    leftLayout->addWidget(add);
    auto *splitter = new QSplitter(this);
    splitter->addWidget(left);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 4);
    splitter->setChildrenCollapsible(false);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    auto *all = new QVBoxLayout(this);
    all->addWidget(intro);
    all->addWidget(splitter, 1);
    all->addWidget(buttons);
    resize(780, 480);
    for (QPushButton *button : findChildren<QPushButton *>())
        button->setAutoDefault(false);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
        if (item && !m_filling)
            showService(item->data(Qt::UserRole).toString());
    });
    connect(m_name, &QLineEdit::editingFinished, this, &AiServicesDialog::keep);
    connect(m_url, &QLineEdit::editingFinished, this, &AiServicesDialog::keep);
    connect(m_enabled, &QCheckBox::clicked, this, &AiServicesDialog::keep);
    connect(m_agents, &QCheckBox::clicked, this, &AiServicesDialog::keep);
    connect(m_key, &QLineEdit::textChanged, this, [this](const QString &text) { m_saveKey->setEnabled(!text.trimmed().isEmpty()); });
    const auto saveKey = [this] {
        const QString text = m_key->text().trimmed();
        if (text.isEmpty())
            return;
        QString error;
        const KeyStore::Kept kept = KeyStore::write(m_current.id, text, &error);
        m_key->clear();
        const QString id = m_current.id;
        showService(id);
        if (kept != KeyStore::Kept::InStore)
            m_keyState->setText(tr("There is no password store that could be used, so the key is known only until the program ends. (%1)").arg(error));
    };
    connect(m_saveKey, &QPushButton::clicked, this, saveKey);
    connect(m_key, &QLineEdit::returnPressed, this, saveKey);
    connect(m_deleteKey, &QPushButton::clicked, this, [this] {
        QString error;
        KeyStore::write(m_current.id, QString(), &error);
        showService(m_current.id);
        if (!error.isEmpty())
            m_keyState->setText(error);
    });
    connect(m_try, &QPushButton::clicked, this, &AiServicesDialog::tryIt);
    connect(m_remove, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, windowTitle(), tr("Remove %1 and its key?").arg(m_current.name)) != QMessageBox::Yes)
            return;
        AiServices::remove(m_current.id);
        fill(QString());
    });
    connect(add, &QPushButton::clicked, this, &AiServicesDialog::addOwn);
    fill(ChatServer::Settings::saved().target().id);
}

QString AiServicesDialog::chosen() const
{
    return m_current.id;
}

void AiServicesDialog::fill(const QString &select)
{
    m_filling = true;
    m_list->clear();
    const QVector<AiService> all = AiServices::all();
    int row = 0;
    const auto heading = [this](const QString &text) {
        auto *item = new QListWidgetItem(text, m_list);
        item->setFlags(Qt::NoItemFlags);
        QFont font = item->font();
        font.setBold(true);
        item->setFont(font);
    };
    for (const bool local : {true, false}) {
        heading(local ? tr("On your computers") : tr("On the internet"));
        for (const AiService &one : all) {
            if (one.isLocal() != local)
                continue;
            auto *item = new QListWidgetItem(QStringLiteral("  ") + (local || !one.enabled ? one.name : tr("%1 (on)").arg(one.name)), m_list);
            item->setData(Qt::UserRole, one.id);
            if (one.id == select || row == 0)
                row = m_list->count() - 1;
        }
    }
    m_filling = false;
    m_list->setCurrentRow(row);
    if (m_list->currentItem())
        showService(m_list->currentItem()->data(Qt::UserRole).toString());
}

void AiServicesDialog::showService(const QString &id)
{
    m_current = AiServices::byId(id);
    const bool local = m_current.isLocal();
    m_filling = true;
    m_title->setText(m_current.name);
    QStringList about;
    if (local)
        about << tr("Runs on your own computer or network: images stay there, and it costs nothing. Install it from its own website, and fetch a model that sees images.");
    else
        about << tr("Images that you send there leave your computer.");
    if (!m_current.terms.isEmpty())
        about << tr("<a href=\"%1\">What it does with them</a>").arg(m_current.terms);
    if (!m_current.keyPage.isEmpty())
        about << tr("<a href=\"%1\">Get a key</a>").arg(m_current.keyPage);
    m_about->setText(about.join(QStringLiteral(" &nbsp; ")));
    m_name->setText(m_current.name);
    m_name->setEnabled(m_current.isOwn);
    m_url->setText(m_current.url);
    m_url->setEnabled(m_current.isOwn || m_current.kind == AiService::Kind::Local);
    m_keyRow->setEnabled(m_current.needsKey || m_current.isOwn);
    const bool hasKey = (m_current.needsKey || m_current.isOwn) && !KeyStore::read(m_current.id).isEmpty();
    m_key->clear();
    m_key->setPlaceholderText(hasKey ? tr("a key is saved") : local ? tr("not needed") : tr("paste your key here"));
    m_saveKey->setEnabled(false);
    m_deleteKey->setEnabled(hasKey);
    m_keyState->setText(!m_current.needsKey ? QString() : tr("It is kept in %1, never in projects or files of this program.").arg(KeyStore::storeName()));
    m_enabled->setText(local ? tr("On your own network: nothing to switch on") : tr("Switched on: images may be sent to %1").arg(m_current.host()));
    m_enabled->setEnabled(!local);
    m_enabled->setChecked(local || m_current.enabled);
    m_agents->setVisible(!local);
    m_agents->setEnabled(m_current.enabled);
    m_agents->setChecked(m_current.forAgents);
    m_remove->setVisible(m_current.isOwn);
    m_try->setEnabled(m_current.canBeAsked());
    m_result->clear();
    m_filling = false;
}

void AiServicesDialog::keep()
{
    if (m_filling || !m_current.isValid())
        return;
    AiService now = m_current;
    if (now.isOwn && !m_name->text().trimmed().isEmpty())
        now.name = m_name->text().simplified();
    if (m_url->isEnabled())
        now.url = m_url->text().trimmed();
    const bool elsewhere = now.host() != m_current.host();
    now.enabled = !now.isLocal() && m_enabled->isEnabled() && m_enabled->isChecked() && !elsewhere;
    now.forAgents = now.enabled && m_agents->isChecked();
    if (now.isOwn && elsewhere) {
        // The key was meant for the other address.
        KeyStore::write(now.id, QString());
        now.needsKey = !now.isLocal();
    }
    if (now.name == m_current.name && now.url == m_current.url && now.enabled == m_current.enabled && now.forAgents == m_current.forAgents)
        return;
    AiServices::save(now);
    fill(now.id);
}

void AiServicesDialog::tryIt()
{
    keep();
    ChatServer::Settings settings;
    settings.setService(m_current);
    m_result->setText(tr("Asking..."));
    const QString id = m_current.id;
    m_server->describeModels(settings, [this, id](const QVector<ChatServer::Model> &models, const QString &error) {
        if (id != m_current.id)
            return;
        QStringList names;
        for (const ChatServer::Model &one : models.mid(0, 6))
            names << one.id;
        m_result->setText(!error.isEmpty() ? QStringLiteral("<span style='color:#f0b95a'>%1</span>").arg(error.toHtmlEscaped())
                                           : tr("It answers, and has %n model(s): %1", nullptr, int(models.size())).arg(names.join(QStringLiteral(", ")).toHtmlEscaped()
                                                                                                                          + (models.size() > 6 ? QStringLiteral(" ...") : QString())));
    });
}

void AiServicesDialog::addOwn()
{
    bool ok = false;
    const QString url = QInputDialog::getText(this, tr("Add a Service"), tr("Its address, up to and with /v1. It has to understand OpenAI's \"chat completions\", as most do:"), QLineEdit::Normal,
                                              QStringLiteral("https://"), &ok).trimmed();
    if (!ok)
        return;
    const QUrl address(url);
    if (!address.isValid() || address.host().isEmpty() || (address.scheme() != QLatin1String("https") && !ChatServer::isLocal(address))) {
        QMessageBox::warning(this, windowTitle(), tr("\"%1\" is no address that can be used. On the internet it has to begin with https://.").arg(url));
        return;
    }
    fill(AiServices::add(address.host(), url).id);
}
