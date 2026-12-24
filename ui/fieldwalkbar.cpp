#include "fieldwalkbar.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>

FieldWalkBar::FieldWalkBar(QWidget *parent)
    : QWidget(parent)
    , m_text(new QLabel(this))
    , m_answers(new QWidget(this))
    , m_row(new QHBoxLayout(m_answers))
    , m_edit(new QLineEdit(this))
    , m_back(new QPushButton(tr("Back"), this))
    , m_skip(new QPushButton(tr("Skip"), this))
    , m_close(new QPushButton(tr("End"), this))
{
    setObjectName(QStringLiteral("fieldWalkBar"));
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet(QStringLiteral("#fieldWalkBar { background: #1f3a2c; } #fieldWalkBar QLabel { color: #d3f5e0; }"));
    m_text->setTextFormat(Qt::RichText);
    m_edit->setObjectName(QStringLiteral("fieldWalkEdit"));
    m_edit->setMaximumWidth(240);
    m_row->setContentsMargins(0, 0, 0, 0);
    m_back->setToolTip(tr("Shift+Tab"));
    m_skip->setToolTip(tr("Tab: leave this one empty and go on"));
    m_close->setToolTip(tr("Esc"));
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 4, 8, 4);
    layout->addWidget(m_text, 1);
    layout->addWidget(m_answers);
    layout->addWidget(m_edit);
    for (QPushButton *button : {m_back, m_skip, m_close}) {
        button->setFocusPolicy(Qt::NoFocus);
        layout->addWidget(button);
    }
    connect(m_back, &QPushButton::clicked, this, [this] { emit moved(-1); });
    connect(m_skip, &QPushButton::clicked, this, [this] { emit moved(1); });
    connect(m_close, &QPushButton::clicked, this, &FieldWalkBar::closed);
    connect(m_edit, &QLineEdit::returnPressed, this, [this] {
        const QVariant value = m_field.accepted(m_edit->text());
        if (value.isValid())
            emit answered(value);
        else if (m_edit->text().trimmed().isEmpty())
            emit moved(1);
        else
            m_edit->selectAll();   // not a number
    });
    hide();
}

void FieldWalkBar::ask(const QString &object, const ClassField &field, const QVariant &now, int step, int steps)
{
    m_field = field;
    m_values.clear();
    while (QLayoutItem *item = m_row->takeAt(0)) {
        if (item->widget()) {
            item->widget()->hide();
            item->widget()->deleteLater();   // its click may have led here
        }
        delete item;
    }
    if (field.kind == ClassField::Kind::YesNo) {
        m_values = {true, false};
    } else if (field.kind == ClassField::Kind::Choice) {
        for (const QString &choice : field.choices)
            m_values.append(choice);
    }
    for (int i = 0; i < m_values.size(); ++i) {
        const QString text = field.kind == ClassField::Kind::YesNo ? (m_values.at(i).toBool() ? tr("Yes") : tr("No")) : m_values.at(i).toString();
        auto *button = new QPushButton(i < 9 ? QStringLiteral("%1  %2").arg(i + 1).arg(text) : text, m_answers);
        button->setFocusPolicy(Qt::NoFocus);
        button->setCheckable(true);
        button->setChecked(now == m_values.at(i));
        connect(button, &QPushButton::clicked, this, [this, i] { answer(i); });
        m_row->addWidget(button);
    }
    m_text->setText(tr("%1 of %2 &nbsp; <b>%3</b> &nbsp; %4?").arg(step + 1).arg(steps).arg(object.toHtmlEscaped(), field.name.toHtmlEscaped()));
    const bool writes = m_values.isEmpty();
    m_edit->setVisible(writes);
    m_edit->setText(writes ? now.toString() : QString());
    m_back->setEnabled(step > 0);
    if (!isVisible())
        qApp->installEventFilter(this);
    show();
    if (writes) {
        m_edit->setFocus();
        m_edit->selectAll();
    }
}

void FieldWalkBar::end()
{
    if (isHidden())
        return;
    qApp->removeEventFilter(this);
    hide();
}

void FieldWalkBar::answer(int choice)
{
    if (choice >= 0 && choice < m_values.size())
        emit answered(m_values.at(choice));
}

bool FieldWalkBar::eventFilter(QObject *watched, QEvent *event)
{
    if ((event->type() != QEvent::KeyPress && event->type() != QEvent::ShortcutOverride) || QApplication::activeModalWidget())
        return QWidget::eventFilter(watched, event);
    // Once for each key, not for every widget that it is offered to.
    if (!watched->isWidgetType() || static_cast<QWidget *>(watched)->window() != window())
        return QWidget::eventFilter(watched, event);
    const auto *key = static_cast<QKeyEvent *>(event);
    const bool plain = !(key->modifiers() & ~(Qt::KeypadModifier | Qt::ShiftModifier));
    const int digit = key->key() - Qt::Key_1;
    const bool number = plain && !(key->modifiers() & Qt::ShiftModifier) && digit >= 0 && digit < std::min<qsizetype>(9, m_values.size());
    const bool forward = plain && key->key() == Qt::Key_Tab;
    const bool back = key->key() == Qt::Key_Backtab;
    const bool stop = key->key() == Qt::Key_Escape;
    if (!number && !forward && !back && !stop)
        return QWidget::eventFilter(watched, event);
    if (event->type() == QEvent::ShortcutOverride) {
        event->accept();   // it is not the shortcut now
        return true;
    }
    if (number)
        answer(digit);
    else if (stop)
        emit closed();
    else
        emit moved(back ? -1 : 1);
    return true;
}
