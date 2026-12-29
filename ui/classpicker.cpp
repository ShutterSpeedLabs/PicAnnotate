#include "classpicker.h"

#include "../core/labelschema.h"

#include <QGuiApplication>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QScreen>
#include <QVBoxLayout>

namespace {

QIcon swatch(const QColor &color)
{
    QPixmap pixmap(12, 12);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawRoundedRect(QRectF(0.5, 0.5, 11, 11), 3, 3);
    return QIcon(pixmap);
}

} // namespace

ClassPicker::ClassPicker(QWidget *parent, const LabelSchema &schema, const QList<int> &recentIds,
                         ShapeType type, int currentId)
    : QDialog(parent, Qt::Popup)
    , m_filter(new QLineEdit(this))
    , m_list(new QListWidget(this))
{
    m_filter->setPlaceholderText(tr("Type to filter classes"));
    m_filter->installEventFilter(this);
    m_list->setUniformItemSizes(true);

    // Recent first, most recent at the top, then the rest in schema order.
    QList<int> order;
    for (int id : recentIds) {
        if (!order.contains(id) && schema.findClass(id))
            order.append(id);
    }
    for (const LabelClass &label : schema.classes()) {
        if (!order.contains(label.id))
            order.append(label.id);
    }

    for (int id : std::as_const(order)) {
        const LabelClass *label = schema.findClass(id);
        if (!label || !label->allows(type))
            continue;
        auto *item = new QListWidgetItem(swatch(label->color), label->name, m_list);
        item->setData(Qt::UserRole, label->id);
        if (label->id == currentId && !m_list->currentItem())
            m_list->setCurrentItem(item);
    }
    if (!m_list->currentItem() && m_list->count() > 0)
        m_list->setCurrentRow(0);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    layout->addWidget(m_filter);
    layout->addWidget(m_list);

    const int rows = std::min(10, std::max(3, m_list->count()));
    resize(240, m_filter->sizeHint().height() + rows * (m_list->sizeHintForRow(0) + 2) + 16);

    connect(m_filter, &QLineEdit::textChanged, this, &ClassPicker::applyFilter);
    connect(m_filter, &QLineEdit::returnPressed, this, [this] {
        if (chosenId() >= 0)
            accept();
    });
    connect(m_list, &QListWidget::itemActivated, this, [this] { accept(); });
}

int ClassPicker::pick(QWidget *parent, const LabelSchema &schema, const QList<int> &recentIds,
                      ShapeType type, int currentId, const QPoint &globalPos)
{
    ClassPicker picker(parent, schema, recentIds, type, currentId);
    if (picker.m_list->count() == 0)
        return -1;

    // Next to the pointer, kept on screen.
    QPoint pos = globalPos + QPoint(12, 12);
    if (const QScreen *screen = QGuiApplication::screenAt(globalPos)) {
        const QRect area = screen->availableGeometry();
        pos.setX(std::min(pos.x(), area.right() - picker.width()));
        pos.setY(std::min(pos.y(), area.bottom() - picker.height()));
    }
    picker.move(pos);
    picker.m_filter->setFocus();
    return picker.exec() == QDialog::Accepted ? picker.chosenId() : -1;
}

void ClassPicker::mousePressEvent(QMouseEvent *event)
{
    // A click beside the list is no reason to throw away what was just drawn: it gets the class
    // that is marked. Escape is the way to drop it.
    if (!rect().contains(event->position().toPoint()) && chosenId() >= 0) {
        accept();
        return;
    }
    QDialog::mousePressEvent(event);
}

void ClassPicker::applyFilter(const QString &text)
{
    const QString needle = text.trimmed();
    QListWidgetItem *firstShown = nullptr;
    for (int i = 0; i < m_list->count(); ++i) {
        QListWidgetItem *item = m_list->item(i);
        const bool show = needle.isEmpty() || item->text().contains(needle, Qt::CaseInsensitive);
        item->setHidden(!show);
        if (show && !firstShown)
            firstShown = item;
    }
    if (!m_list->currentItem() || m_list->currentItem()->isHidden())
        m_list->setCurrentItem(firstShown);
}

int ClassPicker::chosenId() const
{
    const QListWidgetItem *item = m_list->currentItem();
    return item && !item->isHidden() ? item->data(Qt::UserRole).toInt() : -1;
}

bool ClassPicker::eventFilter(QObject *watched, QEvent *event)
{
    // Up/Down move through the list while the filter keeps the focus.
    if (watched == m_filter && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_PageUp
            || key == Qt::Key_PageDown) {
            QCoreApplication::sendEvent(m_list, event);
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}
