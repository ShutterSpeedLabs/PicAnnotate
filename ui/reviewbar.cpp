#include "reviewbar.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>

ReviewBar::ReviewBar(QWidget *parent)
    : QWidget(parent)
    , m_text(new QLabel(this))
    , m_checked(new QPushButton(tr("Right"), this))
    , m_needsFix(new QPushButton(tr("Needs Fixing..."), this))
    , m_fixed(new QPushButton(tr("Fixed"), this))
    , m_next(new QPushButton(tr("Next"), this))
    , m_close(new QPushButton(tr("End Review"), this))
{
    setObjectName(QStringLiteral("reviewBar"));
    setAttribute(Qt::WA_StyledBackground);
    m_text->setWordWrap(true);
    m_text->setTextFormat(Qt::PlainText);
    m_checked->setToolTip(tr("The labels of this image are right: mark it checked, and go to the next one"));
    m_needsFix->setToolTip(tr("Say what is wrong, for whoever fixes it, and go to the next image"));
    m_fixed->setToolTip(tr("Mark this image done again, so that it can be checked"));
    m_next->setToolTip(tr("The next image that waits to be checked"));
    m_checked->setObjectName(QStringLiteral("reviewRight"));
    m_needsFix->setObjectName(QStringLiteral("reviewNeedsFix"));
    m_fixed->setObjectName(QStringLiteral("reviewFixed"));
    m_next->setObjectName(QStringLiteral("reviewNext"));
    m_close->setObjectName(QStringLiteral("reviewEnd"));
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 4, 8, 4);
    layout->addWidget(m_text, 1);
    for (QPushButton *button : {m_checked, m_needsFix, m_fixed, m_next, m_close}) {
        button->setFocusPolicy(Qt::NoFocus);   // keys go to the image
        layout->addWidget(button);
    }
    connect(m_checked, &QPushButton::clicked, this, &ReviewBar::checkedClicked);
    connect(m_needsFix, &QPushButton::clicked, this, &ReviewBar::needsFixClicked);
    connect(m_fixed, &QPushButton::clicked, this, &ReviewBar::fixedClicked);
    connect(m_next, &QPushButton::clicked, this, &ReviewBar::nextClicked);
    connect(m_close, &QPushButton::clicked, this, &ReviewBar::closed);
    hide();
}

void ReviewBar::setState(bool reviewing, ReviewStatus status, const QString &note, const Counts &counts)
{
    const bool needsFix = status == ReviewStatus::NeedsFix;
    QString text;
    if (needsFix)
        text = note.isEmpty() ? tr("This image needs fixing.") : tr("To fix: %1").arg(note);
    else if (status == ReviewStatus::Checked)
        text = tr("Checked.");
    else if (status == ReviewStatus::Completed && !note.isEmpty())
        text = tr("Fixed, it says. It was: %1").arg(note);
    else if (status == ReviewStatus::Completed)
        text = tr("Done. Is it right?");
    else if (counts.hereWaits)
        text = tr("Is it right?");
    else
        text = tr("Not marked done yet.");
    if (reviewing) {
        text += QStringLiteral("\n") + tr("%1 to check, %2 to fix, %3 checked").arg(counts.waiting).arg(counts.needsFix).arg(counts.checked);
    }
    m_text->setText(text);
    m_checked->setVisible(reviewing);
    m_checked->setEnabled(status != ReviewStatus::Checked);
    m_needsFix->setVisible(reviewing);
    m_needsFix->setText(needsFix ? tr("Change Note...") : tr("Needs Fixing..."));
    m_fixed->setVisible(needsFix);
    m_next->setVisible(reviewing);
    m_next->setEnabled(counts.waiting > 0);
    m_close->setVisible(reviewing);
    setProperty("needsFix", needsFix);
    setStyleSheet(needsFix ? QStringLiteral("#reviewBar { background: #4a3517; } #reviewBar QLabel { color: #ffd9a0; }")
                           : QStringLiteral("#reviewBar { background: #1f2a3a; } #reviewBar QLabel { color: #cfe0ff; }"));
    setVisible(reviewing || needsFix);
}
