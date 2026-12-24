#include "qualityreport.h"

#include "../core/project.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDate>
#include <QFileInfo>
#include <QPainter>

#include <algorithm>

namespace QualityReport {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("QualityReport", text);
}

QByteArray cell(QString text)
{
    if (text.contains(QLatin1Char(',')) || text.contains(QLatin1Char('"')) || text.contains(QLatin1Char('\n')))
        text = QLatin1Char('"') + text.replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"');
    return text.toUtf8();
}

QByteArray picture(const Project &project, const QualityCheck::Item &item)
{
    QImage image = project.frameAt(item.frame);
    if (image.isNull())
        return {};
    QRectF box;
    for (const AnnoShape &shape : item.shape.isEmpty() ? QVector<AnnoShape>() : project.resolvedShapes(item.frame)) {
        if (shape.ref() == item.shape)
            box = shape.boundingRect();
    }
    image = image.convertToFormat(QImage::Format_RGB32);
    if (box.isValid()) {
        QPainter p(&image);
        p.setPen(QPen(QColor(0xff, 0x40, 0x40), std::max(2.0, image.width() / 300.0)));
        p.drawRect(box);
        p.end();
        // A small label on a large image could not be seen.
        const double side = std::max({box.width() * 3, box.height() * 3, image.width() / 4.0});
        image = image.copy(QRectF(box.center().x() - side / 2, box.center().y() - side / 2, side, side).toAlignedRect().intersected(image.rect()));
    }
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    buffer.open(QIODevice::WriteOnly);
    image.scaled(240, 180, Qt::KeepAspectRatio, Qt::SmoothTransformation).save(&buffer, "JPG", 82);
    return jpeg.toBase64();
}

} // namespace

QByteArray toHtml(const Project &project, const QVector<QualityCheck::Finding> &findings, const std::function<bool(int, int)> &progress, int picturesEach)
{
    int total = 0;
    int things = 0;
    for (const QualityCheck::Finding &finding : findings) {
        total += int(std::min<qsizetype>(picturesEach, finding.items.size()));
        things += int(finding.items.size());
    }
    QString html = QStringLiteral(
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width\"><title>%1</title><style>"
        "body{font:15px/1.5 system-ui,sans-serif;max-width:1000px;margin:2em auto;padding:0 1em;color:#1c1f26;background:#fff}"
        "h1{font-size:1.5em}h2{font-size:1.1em;margin:2em 0 .2em}.problem{border-left:4px solid #dc3c3d}.advice{border-left:4px solid #e0a020}"
        ".note{border-left:4px solid #9aa3af}section{padding-left:.9em}.grid{display:flex;flex-wrap:wrap;gap:10px;margin:.6em 0}"
        "figure{margin:0;width:240px}figcaption{font-size:.8em;color:#555;overflow-wrap:anywhere}img{max-width:240px;display:block}"
        "</style></head><body><h1>%1</h1><p>%2</p>").arg(tr("Dataset quality"),
        tr("%1, %2. %3 images; %4 findings.").arg(QFileInfo(project.sourcePath()).fileName().toHtmlEscaped(), QDate::currentDate().toString(Qt::ISODate))
            .arg(project.frameCount()).arg(things));
    if (findings.isEmpty())
        html += QStringLiteral("<p>%1</p>").arg(tr("Nothing needs attention."));
    int done = 0;
    for (const QualityCheck::Finding &finding : findings) {
        const char *level = finding.level == QualityCheck::Level::Problem ? "problem" : finding.level == QualityCheck::Level::Advice ? "advice" : "note";
        html += QStringLiteral("<section class=\"%1\"><h2>%2</h2><p>%3</p><div class=\"grid\">")
                    .arg(QLatin1String(level), finding.title.toHtmlEscaped(), finding.detail.toHtmlEscaped());
        for (const QualityCheck::Item &item : finding.items.mid(0, picturesEach)) {
            if (progress && !progress(done++, total))
                return {};
            const QByteArray image = picture(project, item);
            html += QStringLiteral("<figure>") + (image.isEmpty() ? QString() : QStringLiteral("<img alt=\"\" src=\"data:image/jpeg;base64,%1\">").arg(QLatin1String(image)))
                    + QStringLiteral("<figcaption>%1<br>%2</figcaption></figure>").arg(project.frameLabel(item.frame).toHtmlEscaped(), item.note.toHtmlEscaped());
        }
        html += QStringLiteral("</div>");
        if (finding.items.size() > picturesEach)
            html += QStringLiteral("<p>%1</p>").arg(tr("and %1 more").arg(finding.items.size() - picturesEach));
        html += QStringLiteral("</section>");
    }
    return (html + QStringLiteral("</body></html>")).toUtf8();
}

QByteArray toCsv(const Project &project, const QVector<QualityCheck::Finding> &findings)
{
    QByteArray out = "\xEF\xBB\xBF" "finding,level,image,class,x,y,width,height,note\n";
    static const char *const levels[] = {"problem", "advice", "note"};
    for (const QualityCheck::Finding &finding : findings) {
        if (finding.items.isEmpty())
            out += cell(finding.id) + ',' + levels[int(finding.level)] + ",,,,,,," + cell(finding.title) + '\n';
        for (const QualityCheck::Item &item : finding.items) {
            out += cell(finding.id) + ',' + levels[int(finding.level)] + ',' + cell(project.frameLabel(item.frame)) + ',';
            QByteArray place = ",,,,";
            for (const AnnoShape &shape : item.shape.isEmpty() ? QVector<AnnoShape>() : project.resolvedShapes(item.frame)) {
                if (shape.ref() != item.shape)
                    continue;
                const LabelClass *label = project.labelSchema().findClass(shape.labelId());
                const QRectF box = shape.boundingRect();
                place = cell(label ? label->name : QString()) + ',' + QByteArray::number(box.x(), 'f', 1) + ',' + QByteArray::number(box.y(), 'f', 1) + ','
                        + QByteArray::number(box.width(), 'f', 1) + ',' + QByteArray::number(box.height(), 'f', 1);
                break;
            }
            out += place + ',' + cell(item.note) + '\n';
        }
    }
    return out;
}

} // namespace QualityReport
