#include "serverchooser.h"

#include "../ai/spending.h"

#include "aiservicesdialog.h"

#include <QGridLayout>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

ServerChooser::ServerChooser(QWidget *parent)
    : QWidget(parent)
    , m_server(new ChatServer(this))
    , m_service(new QComboBox(this))
    , m_url(new QLineEdit(this))
    , m_model(new QComboBox(this))
    , m_again(new QToolButton(this))
    , m_problem(new QLabel(this))
{
    m_service->setObjectName(QStringLiteral("aiService"));
    m_service->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_service->setMinimumContentsLength(14);
    m_service->setToolTip(tr("A program on your computer or network, or a service on the internet that you have switched on"));
    m_url->setObjectName(QStringLiteral("serverUrl"));
    m_url->setToolTip(tr("Where the program answers: on this computer or on another one of your own network. Images are only sent there."));
    m_model->setObjectName(QStringLiteral("serverModel"));
    m_model->setEditable(true);
    m_model->setInsertPolicy(QComboBox::NoInsert);
    m_model->lineEdit()->setPlaceholderText(tr("model, e.g. qwen3-vl:8b"));
    m_model->setToolTip(tr("It must be a model that sees images, such as Qwen3-VL, Qwen3.5 or Gemma 4"));
    m_model->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_model->setMinimumContentsLength(16);
    m_again->setText(tr("Look"));
    m_again->setToolTip(tr("Ask which models there are"));
    m_problem->setWordWrap(true);
    m_problem->hide();
    auto *row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->addWidget(m_service, 2);
    row->addWidget(m_url, 2);
    row->addWidget(m_model, 3);
    row->addWidget(m_again);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    layout->addLayout(row);
    layout->addWidget(m_problem);
    fillServices();

    connect(m_service, &QComboBox::activated, this, [this] {
        const QString id = m_service->currentData().toString();
        if (!id.isEmpty()) {
            takeService(id);
            return;
        }
        // The last entry: set them up.
        AiServicesDialog dialog(this);
        dialog.exec();
        fillServices();
        const QString chosen = dialog.chosen();
        takeService(AiServices::byId(chosen).canBeAsked() ? chosen : m_settings.target().id);
    });
    connect(m_url, &QLineEdit::editingFinished, this, [this] {
        if (!m_url->isModified())
            return;
        m_url->setModified(false);
        m_settings.url = m_url->text().trimmed();
        AiService service = AiServices::byId(m_settings.service);
        if (service.isValid() && service.isLocal() && ChatServer::isLocal(QUrl(m_settings.url))) {
            service.url = m_settings.url;
            AiServices::save(service);
        } else {
            m_settings.service.clear();
        }
        askForModels();
    });
    connect(m_again, &QToolButton::clicked, this, &ServerChooser::askForModels);
    connect(m_model, &QComboBox::editTextChanged, this, &ServerChooser::changed);
}

void ServerChooser::fillServices()
{
    const QSignalBlocker blocker(m_service);
    m_service->clear();
    for (const AiService &one : AiServices::all()) {
        if (one.canBeAsked())
            m_service->addItem(one.isLocal() ? one.name : tr("%1 (internet)").arg(one.name), one.id);
    }
    m_service->insertSeparator(m_service->count());
    m_service->addItem(tr("AI Services..."), QString());
}

void ServerChooser::takeService(const QString &id)
{
    const AiService service = AiServices::byId(id);
    if (service.isValid()) {
        m_settings.setService(service);
        const QSignalBlocker blocker(m_model);
        m_model->clear();
        m_model->setEditText(service.model);
    }
    setSettings(m_settings);
    if (!isVisible())
        askForModels();
}

void ServerChooser::setSettings(const ChatServer::Settings &settings)
{
    m_settings = settings;
    const AiService target = settings.target();
    {
        const QSignalBlocker blocker(m_service);
        int index = m_service->findData(target.id);
        if (index < 0) {
            // An address without a name, of an earlier version or a test.
            m_service->insertItem(0, target.name.isEmpty() ? tr("own address") : target.name, target.id);
            index = 0;
        }
        m_service->setCurrentIndex(index);
    }
    m_url->setText(target.isValid() && settings.service.isEmpty() ? settings.url : target.url);
    m_url->setVisible(target.isLocal() || target.id == QLatin1String("local"));
    m_model->setEditText(settings.model);
    if (isVisible())
        askForModels();
}

void ServerChooser::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (!hasAsked() && isEnabled())
        QTimer::singleShot(0, this, &ServerChooser::askForModels);
}

ChatServer::Settings ServerChooser::settings() const
{
    ChatServer::Settings settings = m_settings;
    if (m_url->isVisibleTo(this) && m_url->text().trimmed() != settings.url) {
        settings.url = m_url->text().trimmed();
        settings.service.clear();
    }
    settings.model = m_model->currentText().trimmed();
    return settings;
}

bool ServerChooser::isReady() const
{
    return ChatServer::mayAsk(settings()) && !settings().model.isEmpty();
}

ChatServer::Model ServerChooser::model() const
{
    const QString chosen = settings().model;
    const auto it = std::find_if(m_models.cbegin(), m_models.cend(), [&chosen](const ChatServer::Model &one) { return one.id == chosen; });
    ChatServer::Model unknown;
    unknown.id = chosen;
    return it == m_models.cend() ? unknown : *it;
}

void ServerChooser::askForModels()
{
    const quint64 mine = ++m_asked;
    m_problem->setStyleSheet(QString());
    m_problem->setText(tr("Asking which models there are..."));
    m_problem->show();
    m_server->describeModels(settings(), [this, mine](const QVector<ChatServer::Model> &models, const QString &error) {
        if (mine != m_asked)
            return;
        m_models = models;
        const QString chosen = m_model->currentText();
        QStringList names;
        {
            const QSignalBlocker blocker(m_model);
            m_model->clear();
            for (const ChatServer::Model &one : models) {
                names << one.id;
                m_model->addItem(one.id);
                if (!one.note.isEmpty())
                    m_model->setItemData(m_model->count() - 1, one.note, Qt::ToolTipRole);
            }
            m_model->setEditText(chosen.isEmpty() ? names.value(0) : chosen);
        }
        const QString note = model().note;
        const QString problem = !error.isEmpty() ? error
                                : !chosen.isEmpty() && !names.contains(chosen) ? tr("There is no model called %1 now. Choose one from the list.").arg(chosen)
                                : !note.isEmpty() ? tr("This model %1.").arg(note) : QString();
        m_problem->setStyleSheet(QStringLiteral("color: #f0b95a;"));
        m_problem->setText(problem);
        m_problem->setVisible(!problem.isEmpty());
        emit changed();
    });
    emit changed();
}

bool ServerChooser::confirm(QWidget *parent, const QVector<Use> &uses)
{
    QStringList lines;
    double price = 0.0;
    bool priced = true;
    for (const Use &use : uses) {
        const AiService service = use.settings.target();
        if (service.isLocal() || use.images <= 0)
            continue;
        lines << tr("<b>%1</b> images go to <b>%2</b> (%3), to the model %4.").arg(QLocale().toString(use.images), service.name.toHtmlEscaped(), service.host().toHtmlEscaped(), use.settings.model.toHtmlEscaped());
        if (!use.model.note.isEmpty())
            lines << tr("This model <b>%1</b>.").arg(use.model.note.toHtmlEscaped());
        const double part = ChatServer::priceOf(use.model, use.images, use.settings.longestSide);
        priced = priced && part >= 0.0;
        price += std::max(0.0, part);
    }
    if (lines.isEmpty())
        return true;
    lines << (priced ? price < 0.01 ? tr("It costs less than one US cent.") : tr("It costs about %1 US dollars, by the prices of the service.").arg(price, 0, 'f', price < 10 ? 2 : 0)
                     : tr("The service does not tell what it costs. Look at its page of prices first."));
    lines << tr("They leave this computer. What the service does with them is in its terms.");
    QMessageBox box(QMessageBox::Question, tr("Send Images to the Internet"), lines.join(QStringLiteral("<br><br>")), QMessageBox::Cancel, parent);
    box.setTextFormat(Qt::RichText);
    // The way to a bill that nobody wanted ends here: at so much it pauses and asks.
    auto *limit = new QDoubleSpinBox(&box);
    limit->setObjectName(QStringLiteral("costLimit"));
    limit->setRange(0.0, 10000.0);
    limit->setDecimals(2);
    limit->setPrefix(QStringLiteral("$ "));
    limit->setSpecialValueText(tr("no limit"));
    limit->setValue(Spending::usualLimit());
    auto *row = new QWidget(&box);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->addWidget(new QLabel(tr("Pause and ask at:"), row));
    rowLayout->addWidget(limit);
    rowLayout->addStretch(1);
    if (auto *grid = qobject_cast<QGridLayout *>(box.layout()))
        grid->addWidget(row, grid->rowCount(), 0, 1, grid->columnCount());
    QPushButton *send = box.addButton(tr("Send Them"), QMessageBox::AcceptRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() != send)
        return false;
    Spending::setUsualLimit(limit->value());
    QVector<ChatServer::Model> models;
    for (const Use &use : uses) {
        models.append(use.model);
        models.last().id = use.settings.model;
    }
    Spending::instance().begin(limit->value(), models);
    return true;
}
