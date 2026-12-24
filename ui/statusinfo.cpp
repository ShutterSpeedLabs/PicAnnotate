#include "statusinfo.h"

#include <QColor>
#include <QEvent>
#include <QFontMetrics>
#include <QLabel>
#include <QStatusBar>

#include <algorithm>
#include <cmath>

StatusInfo::StatusInfo(QStatusBar *bar)
    : QObject(bar)
{
    m_cursor = addField(bar, QStringLiteral("x 00000  y 00000"),
                        tr("Pointer position in image pixels"));
    m_pixel = addField(bar, QStringLiteral("RGB 000 000 000"),
                       tr("Value of the pixel under the pointer"));
    m_zoom = addField(bar, QStringLiteral("6400%"), tr("Zoom (Ctrl+1 for 100%, F to fit)"));
    m_image = addField(bar, QStringLiteral("00000 × 00000"), tr("Image size in pixels"));
    m_shapes = addField(bar, QStringLiteral("0000 shapes"), tr("Shapes on this frame"));
    m_model = addField(bar, QStringLiteral("YOLOv8n-seg — segmentation"),
                       QString());
    clearCursor();
    setShapeCount(0);
    m_bar = bar;
    bar->installEventFilter(this);
}

bool StatusInfo::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_bar && (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest))
        makeRoom();
    return QObject::eventFilter(watched, event);
}

void StatusInfo::makeRoom()
{
    // What others say there (the computer that models run on, what they do) goes first; of
    // the fields here the least important ones give way in a narrow window.
    const QList<QLabel *> fields{m_pixel, m_image, m_cursor, m_shapes, m_zoom, m_model};
    constexpr int kBetween = 6, kMessages = 170;
    int needed = kMessages;
    for (const QWidget *one : m_bar->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) {
        const bool mine = std::any_of(fields.cbegin(), fields.cend(), [one](const QLabel *field) { return field == one; });
        if (mine || !one->isHidden())
            needed += std::clamp(one->sizeHint().width(), one->minimumWidth(), std::max(one->minimumWidth(), one->maximumWidth())) + kBetween;
    }
    for (QLabel *field : fields) {
        const bool room = needed <= m_bar->width();
        if (!room)
            needed -= std::max(field->sizeHint().width(), field->minimumWidth()) + kBetween;
        if (field->isHidden() == room)
            field->setVisible(room);
    }
}

QLabel *StatusInfo::addField(QStatusBar *bar, const QString &widest, const QString &toolTip)
{
    auto *label = new QLabel(bar);
    label->setToolTip(toolTip);
    label->setMinimumWidth(QFontMetrics(label->font()).horizontalAdvance(widest) + 12);
    label->setAlignment(Qt::AlignCenter);
    bar->addPermanentWidget(label);
    return label;
}

void StatusInfo::setCursor(const QPointF &imagePos, bool insideImage, const QColor &pixel)
{
    m_cursor->setText(QStringLiteral("x %1  y %2")
                          .arg(static_cast<int>(std::floor(imagePos.x())))
                          .arg(static_cast<int>(std::floor(imagePos.y()))));
    if (!insideImage || !pixel.isValid()) {
        m_pixel->clear();
        return;
    }
    if (pixel.red() == pixel.green() && pixel.green() == pixel.blue())
        m_pixel->setText(QStringLiteral("I %1").arg(pixel.red()));
    else
        m_pixel->setText(QStringLiteral("RGB %1 %2 %3")
                             .arg(pixel.red())
                             .arg(pixel.green())
                             .arg(pixel.blue()));
}

void StatusInfo::clearCursor()
{
    m_cursor->clear();
    m_pixel->clear();
}

void StatusInfo::setZoom(double factor)
{
    m_zoom->setText(QStringLiteral("%1%").arg(qRound(factor * 100.0)));
}

void StatusInfo::setImageSize(const QSize &size)
{
    if (size.isEmpty())
        m_image->clear();
    else
        m_image->setText(QStringLiteral("%1 × %2").arg(size.width()).arg(size.height()));
}

void StatusInfo::setShapeCount(int count)
{
    m_shapes->setText(count == 1 ? tr("1 shape") : tr("%1 shapes").arg(count));
}

void StatusInfo::setModel(const QString &text, const QString &toolTip)
{
    m_model->setText(text);
    m_model->setToolTip(toolTip);
}
