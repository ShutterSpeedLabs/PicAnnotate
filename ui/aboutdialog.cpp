#include "aboutdialog.h"

#include "branding.h"
#include "theme.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

AboutDialog::AboutDialog(const QString &detailsHtml, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("About PicAnnotate"));
    setObjectName(QStringLiteral("aboutDialog"));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(28, 28, 28, 20);
    layout->setSpacing(10);

    m_wordmark = new QLabel(this);
    m_wordmark->setObjectName(QStringLiteral("aboutWordmark"));
    m_wordmark->setPixmap(Branding::wordmark(56, Theme::Color::text(), devicePixelRatioF()));
    m_wordmark->setAccessibleName(QStringLiteral("PicAnnotate"));
    layout->addWidget(m_wordmark, 0, Qt::AlignHCenter);
    layout->addSpacing(4);

    auto *version = new QLabel(tr("Version %1").arg(Branding::version()), this);
    version->setStyleSheet(QStringLiteral("color: %1;").arg(Theme::Color::muted().name()));
    layout->addWidget(version, 0, Qt::AlignHCenter);

    auto *tagline = new QLabel(Branding::tagline() + QLatin1Char('.'), this);
    tagline->setWordWrap(true);
    tagline->setAlignment(Qt::AlignHCenter);
    layout->addWidget(tagline);
    layout->addSpacing(6);

    auto *details = new QLabel(detailsHtml, this);
    details->setObjectName(QStringLiteral("aboutDetails"));
    details->setTextFormat(Qt::RichText);
    details->setWordWrap(true);
    details->setTextInteractionFlags(Qt::TextBrowserInteraction);
    details->setOpenExternalLinks(true);
    layout->addWidget(details);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok, this);
    buttons->button(QDialogButtonBox::Ok)->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    layout->addSpacing(6);
    layout->addWidget(buttons);

    setFixedWidth(480);
}
