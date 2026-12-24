#include "placestatus.h"

#include "../ai/graphicscards.h"
#include "../ai/gputrials.h"
#include "../ai/modelmanager.h"
#include "../remote/computerfacts.h"
#include "../remote/workplace.h"

#include <QAction>
#include <QActionGroup>
#include <QHostAddress>
#include <QJsonArray>
#include <QMenu>
#include <QPainter>
#include <QRegularExpression>
#include <QStyle>
#include <QStyleOptionToolButton>
#include <QTimer>

QSize ShortLabel::minimumSizeHint() const
{
    return QSize(20, QLabel::minimumSizeHint().height());
}

void ShortLabel::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setPen(palette().color(foregroundRole()));
    painter.drawText(contentsRect(), Qt::AlignVCenter | Qt::AlignRight, fontMetrics().elidedText(text(), Qt::ElideRight, contentsRect().width()));
}

PlaceStatus::PlaceStatus(QAction *manage, QWidget *parent)
    : QToolButton(parent)
    , m_manage(manage)
    , m_timer(new QTimer(this))
    , m_ownName(ComputerFacts::name())
    , m_ownAddress(ComputerFacts::address())
{
    setObjectName(QStringLiteral("placeButton"));
    setAutoRaise(true);
    setPopupMode(QToolButton::InstantPopup);
    setToolButtonStyle(Qt::ToolButtonTextOnly);
    setMenu(new QMenu(this));
    connect(menu(), &QMenu::aboutToShow, this, &PlaceStatus::fillMenu);
    connect(&WorkPlace::instance(), &WorkPlace::changed, this, &PlaceStatus::refresh);
    connect(&WorkPlace::instance(), &WorkPlace::stateChanged, this, &PlaceStatus::refresh);
    connect(&ModelManager::instance(), &ModelManager::preferredProviderChanged, this, &PlaceStatus::refresh);
    connect(&GpuTrials::instance(), &GpuTrials::finished, this, &PlaceStatus::refresh);
    connect(m_timer, &QTimer::timeout, this, &PlaceStatus::askMemory);
    m_timer->start(5000);
    refresh();
}

QString PlaceStatus::shortCard(const QString &name)
{
    static const QRegularExpression marks(QStringLiteral("\\((R|TM|C)\\)|\\b(NVIDIA|GeForce|Intel|AMD|Apple|Graphics|Corporation|Laptop GPU|GPU)\\b"), QRegularExpression::CaseInsensitiveOption);
    // "NVIDIA GeForce RTX 5090, 32 GB, driver 610" and the like.
    const QString first = name.section(QLatin1Char(','), 0, 0);
    const QString plain = QString(first).remove(marks).simplified();
    return plain.isEmpty() ? first.simplified() : plain;
}

QSize PlaceStatus::sizeHint() const
{
    // Qt leaves out the small arrow of the menu.
    return QSize(fontMetrics().horizontalAdvance(text()) + kAround, QToolButton::sizeHint().height());
}

QSize PlaceStatus::minimumSizeHint() const
{
    return QSize(std::min(140, sizeHint().width()), QToolButton::minimumSizeHint().height());
}

void PlaceStatus::showEvent(QShowEvent *event)
{
    QToolButton::showEvent(event);
    QTimer::singleShot(0, this, &PlaceStatus::askMemory);
}

void PlaceStatus::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    QStyleOptionToolButton option;
    initStyleOption(&option);
    option.text = fontMetrics().elidedText(text(), Qt::ElideRight, width() - kAround + 1);
    style()->drawComplexControl(QStyle::CC_ToolButton, &option, &painter, this);
}

void PlaceStatus::refresh()
{
    const RemoteLink *link = WorkPlace::link();
    const QString id = WorkPlace::computerId();
    if (m_cardOf != id) {
        m_card = QJsonObject();
        m_cardOf = id;
    }
    const QString dot = QStringLiteral(" \u00B7 ");
    const bool processor = ModelManager::instance().preferredProvider() == ExecutionProvider::Cpu;
    QStringList parts;
    QString tip, colour = QStringLiteral("#12A594");
    QString card;
    bool trying = false;
    if (!link) {
        parts << tr("This computer, %1").arg(m_ownName);
        if (!m_ownAddress.isEmpty())
            parts << m_ownAddress;
        for (const GraphicsCard &one : GraphicsCards::list()) {
            if (card.isEmpty() || one.name.contains(QLatin1String("NVIDIA")))
                card = one.name;
        }
        trying = GpuTrials::instance().isRunning();
        tip = tr("AI models and trainings run on this computer.");
    } else {
        const RemoteComputer computer = RemoteComputers::byId(id);
        const QJsonObject about = link->about();
        parts << computer.name;
        // What was typed in may be a name; the helper knows the address.
        const QString address = QHostAddress(computer.host).isNull() ? about[QStringLiteral("address")].toString() : computer.host;
        if (!address.isEmpty())
            parts << address;
        if (link->state() == RemoteLink::State::Failed || link->state() == RemoteLink::State::Off) {
            setText(QStringLiteral("\u25CF ") + (parts << tr("no connection")).join(dot));
            setToolTip(tr("AI models should run on %1, but there is no connection. %2").arg(computer.name, link->problem()));
            setStyleSheet(QStringLiteral("color: #f0b95a;"));
            updateGeometry();
            return;
        }
        if (link->state() == RemoteLink::State::Connecting) {
            setText(QStringLiteral("\u25CB ") + (parts << tr("connecting ...")).join(dot));
            setToolTip(QString());
            setStyleSheet(QString());
            updateGeometry();
            return;
        }
        card = about[QStringLiteral("card")].toString(about[QStringLiteral("cards")].toArray().first().toString());
        trying = about[QStringLiteral("trying")].toBool();
        tip = tr("AI models and trainings run on %1.").arg(computer.name);
        if (m_card.isEmpty())
            m_card = about;
    }
    if (trying && processor) {
        parts << tr("trying its card");
        tip += QLatin1Char(' ') + tr("The graphics card (%1) is being tried; until then models run on the processor.").arg(card);
    } else if (processor) {
        parts << tr("processor");
        tip += QLatin1Char(' ') + (card.isEmpty() ? tr("It has no graphics card.") : tr("Its graphics card (%1) is not used by them.").arg(card));
    } else {
        parts << shortCard(card);
        tip += QLatin1Char(' ') + tr("They use its graphics card: %1.").arg(card);
    }
    if (const double all = m_card.value(QStringLiteral("memory_gb")).toDouble(); all > 0) {
        const double used = m_card.value(QStringLiteral("memory_used_gb")).toDouble();
        parts << tr("%1 of %2 GB").arg(used, 0, 'f', used < 10 ? 1 : 0).arg(all, 0, 'f', 0);
        tip += QLatin1Char(' ') + tr("%1 GB of its memory are free.").arg(all - used, 0, 'f', 1);
    }
    setText(QStringLiteral("\u25CF ") + parts.join(dot));
    setToolTip(tip + QLatin1Char('\n') + tr("Click to choose another computer."));
    setStyleSheet(QStringLiteral("color: %1;").arg(colour));
    updateGeometry();
}

void PlaceStatus::askMemory()
{
    if (m_asking || !isVisible() || window()->isMinimized())
        return;
    const QString id = WorkPlace::computerId();
    const auto take = [this, id](const QJsonObject &card) {
        m_asking = false;
        if (id != WorkPlace::computerId() || card.isEmpty())
            return;
        m_card = card;
        refresh();
    };
    RemoteLink *link = WorkPlace::link();
    if (!link) {
        if (!ComputerFacts::canAskCard())
            return;
        m_asking = true;
        ComputerFacts::askCard(this, take);
    } else if (link->state() == RemoteLink::State::Ready && link->about()[QStringLiteral("memory_gb")].toDouble() > 0) {
        m_asking = true;
        link->ask({{"op", "card"}}, {}, this, [take](const RemoteAnswer &answer) { take(answer.ok ? answer.data : QJsonObject()); }, 15000);
    }
}

void PlaceStatus::fillMenu()
{
    menu()->clear();
    menu()->addSection(tr("AI models and trainings run on"));
    const QString now = WorkPlace::computerId();
    auto *group = new QActionGroup(menu());
    const auto offer = [&](const QString &name, const QString &id) {
        QAction *place = menu()->addAction(name);
        place->setCheckable(true);
        place->setChecked(id == now);
        group->addAction(place);
        connect(place, &QAction::triggered, this, [id] { WorkPlace::instance().setComputer(id); });
    };
    offer(m_ownAddress.isEmpty() ? tr("This computer, %1").arg(m_ownName) : tr("This computer, %1 (%2)").arg(m_ownName, m_ownAddress), QString());
    for (const RemoteComputer &one : RemoteComputers::all()) {
        if (one.isSetUp())
            offer(QStringLiteral("%1 (%2%3)").arg(one.name, one.host, one.card.isEmpty() ? QString() : QStringLiteral(", ") + shortCard(one.card)), one.id);
    }
    menu()->addSeparator();
    if (RemoteLink *link = WorkPlace::link(); link && link->state() == RemoteLink::State::Failed)
        connect(menu()->addAction(tr("Connect Again")), &QAction::triggered, link, [link] { link->connectNow(); });
    menu()->addAction(m_manage);
}
