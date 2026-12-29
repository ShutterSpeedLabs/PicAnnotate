#ifndef LOSSCHART_H
#define LOSSCHART_H

#include "theme.h"

#include <QPolygonF>
#include <QPainter>
#include <QPainterPath>
#include <QWidget>

#include <algorithm>

// The loss over the steps so far: raw values pale, their running average on top.
class LossChart : public QWidget
{
public:
    explicit LossChart(QWidget *parent)
        : QWidget(parent)
    {
        setMinimumHeight(130);
        setToolTip(QObject::tr("How wrong the model still is on the samples it trains on. It should fall quickly at first and "
                               "then more slowly. When it hardly moves, more epochs do not help."));
    }

    // `heldOut`: the same on samples that it is not trained on, where that is known.
    void setLoss(const QVector<QPointF> &loss, int steps, const QVector<QPointF> &heldOut = {})
    {
        m_loss = loss;
        m_heldOut = heldOut;
        m_steps = steps;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), Theme::Color::base());
        const QFontMetrics metrics = p.fontMetrics();
        const QRectF area = QRectF(rect()).adjusted(metrics.horizontalAdvance(QStringLiteral("00.00")) + 12, 10, -12,
                                                    -metrics.height() - 8);
        p.setPen(Theme::Color::muted());
        if (m_loss.size() < 2) {
            p.drawText(rect(), Qt::AlignCenter, QObject::tr("The loss will be drawn here"));
            return;
        }
        double highest = 0.0;
        for (const QPointF &one : m_loss + m_heldOut)
            highest = std::max(highest, one.y());
        highest = std::max(highest * 1.05, 1e-6);
        const double last = std::max<double>(m_steps, m_loss.last().x());
        const auto place = [&](const QPointF &one) {
            return QPointF(area.left() + one.x() / last * area.width(), area.bottom() - one.y() / highest * area.height());
        };
        for (int i = 0; i <= 2; ++i) {
            const double y = area.bottom() - i * area.height() / 2;
            p.setPen(Theme::Color::border());
            p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
            p.setPen(Theme::Color::muted());
            p.drawText(QRectF(0, y - metrics.height() / 2.0, area.left() - 6, metrics.height()), Qt::AlignRight,
                       QString::number(highest * i / 2, 'f', 2));
        }
        p.drawText(QRectF(area.left(), area.bottom() + 3, area.width(), metrics.height()), Qt::AlignLeft, QStringLiteral("0"));
        p.drawText(QRectF(area.left(), area.bottom() + 3, area.width(), metrics.height()), Qt::AlignRight,
                   QObject::tr("step %1").arg(int(last)));

        QPainterPath raw, smooth;
        double average = m_loss.first().y();
        for (int i = 0; i < m_loss.size(); ++i) {
            average = 0.85 * average + 0.15 * m_loss.at(i).y();
            const QPointF a = place(m_loss.at(i)), b = place(QPointF(m_loss.at(i).x(), average));
            if (i == 0) {
                raw.moveTo(a);
                smooth.moveTo(b);
            } else {
                raw.lineTo(a);
                smooth.lineTo(b);
            }
        }
        QColor pale = Theme::Color::accent();
        pale.setAlpha(90);
        p.setPen(QPen(pale, 1));
        p.drawPath(raw);
        p.setPen(QPen(Theme::Color::accent(), 2));
        p.drawPath(smooth);
        if (m_heldOut.isEmpty())
            return;
        // Where this one turns up again, the model learns its samples by heart. A ring marks the
        // best, which is the version that is kept.
        const QColor other(0xf0, 0xb9, 0x5a);
        const auto best = std::min_element(m_heldOut.cbegin(), m_heldOut.cend(), [](const QPointF &a, const QPointF &b) { return a.y() < b.y(); });
        QPolygonF line;
        for (const QPointF &one : std::as_const(m_heldOut))
            line.append(place(one));
        p.setPen(QPen(other, 2, Qt::DashLine));
        p.drawPolyline(line);
        p.setPen(QPen(other, 2));
        for (const QPointF &at : std::as_const(line)) {
            p.setBrush(other);
            p.drawEllipse(at, 2.5, 2.5);
        }
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(place(*best), 7, 7);
        const QString trained = QObject::tr("trained on"), held = QObject::tr("held out, best at step %1").arg(int(best->x()));
        const double right = area.right() - 4;
        p.drawText(QRectF(area.left(), area.top(), right - area.left(), metrics.height()), Qt::AlignRight, held);
        p.setPen(Theme::Color::accent());
        p.drawText(QRectF(area.left(), area.top() + metrics.height(), right - area.left(), metrics.height()), Qt::AlignRight, trained);
    }

private:
    QVector<QPointF> m_loss, m_heldOut;
    int m_steps = 0;
};

#endif // LOSSCHART_H
