#include "welcomeoverlay.h"

#include "branding.h"
#include "theme.h"

#include <QAction>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace {

// "&Open Folder..." -> "Open Folder"
QString buttonText(const QAction *action)
{
    QString text = action->text();
    text.remove(QLatin1Char('&'));
    if (text.endsWith(QStringLiteral("...")))
        text.chop(3);
    else if (text.endsWith(QChar(0x2026)))
        text.chop(1);
    return text.trimmed();
}

} // namespace

WelcomeOverlay::WelcomeOverlay(QWidget *host, const QList<QAction *> &actions)
    : QWidget(host)
    , m_host(host)
{
    setObjectName(QStringLiteral("welcomeOverlay"));

    auto *outer = new QVBoxLayout(this);
    outer->addStretch(3);

    m_wordmark = new QLabel(this);
    m_wordmark->setObjectName(QStringLiteral("welcomeWordmark"));
    m_wordmark->setAccessibleName(QStringLiteral("PicAnnotate"));
    outer->addWidget(m_wordmark, 0, Qt::AlignHCenter);
    outer->addSpacing(10);

    auto *tagline = new QLabel(Branding::tagline(), this);
    tagline->setAlignment(Qt::AlignHCenter);
    tagline->setWordWrap(true);
    tagline->setStyleSheet(QStringLiteral("color: %1; font-size: 10pt;")
                               .arg(Theme::Color::muted().name()));
    outer->addWidget(tagline);
    outer->addSpacing(28);

    auto *row = new QHBoxLayout;
    row->setSpacing(10);
    row->addStretch(1);
    for (QAction *action : actions) {
        if (!action)
            continue;
        auto *button = new QPushButton(action->icon(), buttonText(action), this);
        button->setToolTip(action->toolTip());
        button->setCursor(Qt::PointingHandCursor);
        button->setMinimumHeight(34);
        connect(button, &QPushButton::clicked, action, &QAction::trigger);
        // A disabled action (nothing to import into, say) disables its button.
        button->setEnabled(action->isEnabled());
        connect(action, &QAction::changed, button, [button, action] {
            button->setEnabled(action->isEnabled());
            button->setIcon(action->icon());
        });
        row->addWidget(button);
        m_buttons.append(button);
    }
    row->addStretch(1);
    outer->addLayout(row);
    outer->addStretch(4);

    refreshWordmark();
    host->installEventFilter(this);
    setGeometry(host->rect());
}

void WelcomeOverlay::refreshWordmark()
{
    m_wordmark->setPixmap(Branding::wordmark(64, Theme::Color::text(), devicePixelRatioF()));
}

bool WelcomeOverlay::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_host && event->type() == QEvent::Resize)
        setGeometry(m_host->rect());
    return QWidget::eventFilter(watched, event);
}

void WelcomeOverlay::changeEvent(QEvent *event)
{
    // Moving to a screen with another scale factor re-renders the logo sharp.
    if (event->type() == QEvent::DevicePixelRatioChange)
        refreshWordmark();
    QWidget::changeEvent(event);
}
