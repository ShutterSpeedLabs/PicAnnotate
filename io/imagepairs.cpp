#include "imagepairs.h"

#include "datasetimporter.h"
#include "datasetrecipe.h"

#include "../core/project.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QSet>
#include <QUuid>

#include <opencv2/core.hpp>

#include <algorithm>
#include <cmath>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("ImagePairs", text);
}

QString stemOf(const QString &name)
{
    return QFileInfo(name).completeBaseName().toLower();
}

bool isImage(const QString &name)
{
    static const QStringList kinds{"jpg", "jpeg", "png", "bmp", "tif", "tiff", "webp"};
    return kinds.contains(QFileInfo(name).suffix().toLower());
}

} // namespace

ImagePairs::ImagePairs(const Project &project, const PairRule &rule)
    : m_project(project)
    , m_rule(rule)
{
    if (!rule.folder.isEmpty()) {
        const QDir root(rule.folder);
        QDirIterator files(rule.folder, QDir::Files, QDirIterator::Subdirectories);
        QStringList names;
        while (files.hasNext()) {
            const QString path = files.next();
            if (isImage(path)) {
                m_files << path;
                names << root.relativeFilePath(path);
            }
        }
        m_names = FrameNames(names);
        if (m_files.isEmpty())
            m_problem = tr("There are no images in %1.").arg(QDir::toNativeSeparators(rule.folder));
    } else if (rule.from == PairRule::From::Name && rule.replace.isEmpty() && rule.with.isEmpty()) {
        m_problem = tr("Say in which folder the second images are, or how their names differ.");
    }
    if (rule.folder.isEmpty()) {
        QStringList names;
        for (int frame = 0; frame < project.frameCount(); ++frame)
            names << project.frameLabel(frame);
        m_names = FrameNames(names);
    }
    if (rule.from == PairRule::From::Table) {
        QFile file(rule.table);
        if (!file.open(QIODevice::ReadOnly)) {
            m_problem = tr("The table %1 cannot be read.").arg(QDir::toNativeSeparators(rule.table));
            return;
        }
        QStringList first;
        QSet<QString> lines;
        while (!file.atEnd()) {
            const QString line = QString::fromUtf8(file.readLine()).trimmed();
            const QStringList cells = line.split(line.contains(QLatin1Char(';')) ? QLatin1Char(';') : line.contains(QLatin1Char('\t')) ? QLatin1Char('\t') : QLatin1Char(','));
            if (cells.size() < 2 || lines.contains(line))
                continue;
            lines << line;
            first << cells.at(0).trimmed().remove(QLatin1Char('"'));
            m_partners << cells.at(1).trimmed().remove(QLatin1Char('"'));
        }
        m_table = FrameNames(first);
        if (m_table.isEmpty())
            m_problem = tr("The table %1 has no lines with two names.").arg(QDir::toNativeSeparators(rule.table));
    }
}

// Every sequence may have an I00000.jpg, so the folders say which one is meant.
QString ImagePairs::wantedFor(int frame) const
{
    const QString label = m_project.frameLabel(frame);
    const QString folder = label.contains(QLatin1Char('/')) ? label.section(QLatin1Char('/'), 0, -2) + QLatin1Char('/') : QString();
    const QString own = stemOf(label);
    QString wanted = own;
    if (m_rule.from == PairRule::From::Table) {
        const int row = m_table.find(label, true);
        const QString partner = row >= 0 ? m_partners.at(row) : QString();
        return partner.isEmpty() || partner.contains(QLatin1Char('/')) || partner.contains(QLatin1Char('\\')) ? partner : folder + partner;
    } else if (!m_rule.replace.isEmpty()) {
        const QString from = m_rule.replace.toLower(), to = m_rule.with.toLower();
        const int at = int(own.lastIndexOf(from));
        // The other way round as well: from the infrared one to the visible one.
        const int back = to.isEmpty() ? -1 : int(own.lastIndexOf(to));
        if (at >= 0 && (back < 0 || from.size() >= to.size() || back != at))
            wanted = own.left(at) + to + own.mid(at + from.size());
        else if (back >= 0)
            wanted = own.left(back) + from + own.mid(back + to.size());
        else
            wanted.clear();
    } else if (!m_rule.with.isEmpty()) {
        wanted = own.endsWith(m_rule.with.toLower()) ? own.chopped(m_rule.with.size()) : own + m_rule.with.toLower();
    }
    return wanted.isEmpty() ? QString() : folder + wanted;
}

int ImagePairs::find(int frame) const
{
    if (m_rule.from == PairRule::From::Table) {
        if (const int row = m_table.find(m_project.frameLabel(frame), true); row < 0)
            return row;
    }
    const QString wanted = wantedFor(frame);
    return wanted.isEmpty() ? FrameNames::kNone : m_names.find(wanted, true);
}

ImagePairs::Partner ImagePairs::of(int frame) const
{
    Partner partner;
    const int found = find(frame);
    if (found < 0)
        return partner;
    if (!m_rule.folder.isEmpty())
        partner.path = m_files.at(found);
    else if (found != frame)
        partner.frame = found;
    return partner;
}

int ImagePairs::unclear() const
{
    int count = 0;
    for (int frame = 0; frame < m_project.frameCount(); ++frame)
        count += find(frame) == FrameNames::kSeveral ? 1 : 0;
    return count;
}

QImage ImagePairs::imageOf(const Partner &partner) const
{
    if (partner.frame >= 0)
        return m_project.frameAt(partner.frame);
    if (partner.path.isEmpty())
        return QImage();
    QImageReader reader(partner.path);
    reader.setAutoTransform(true);
    return reader.read();
}

int ImagePairs::count() const
{
    int count = 0;
    for (int frame = 0; frame < m_project.frameCount(); ++frame)
        count += of(frame).isValid() ? 1 : 0;
    return count;
}

QTransform ImagePairs::transformFor(const PairRule &rule, const QSize &from, const QSize &to)
{
    const double w = std::max(1, from.width()), h = std::max(1, from.height());
    if (rule.correction.size() != 6)
        return QTransform::fromScale(to.width() / w, to.height() / h);
    const QVector<double> &c = rule.correction;
    // (x / w, y / h) -> correction -> (X / W, Y / H)
    return QTransform(c.at(0) / w * to.width(), c.at(3) / w * to.height(), c.at(1) / h * to.width(), c.at(4) / h * to.height(), c.at(2) * to.width(), c.at(5) * to.height());
}

QVector<double> ImagePairs::correctionFrom(const QVector<QPointF> &here, const QVector<QPointF> &there, double *off)
{
    const qsizetype count = std::min(here.size(), there.size());
    if (off)
        *off = 0.0;
    if (count < 3)
        return {};
    // Least squares, both lines at once: x' = a x + b y + c, y' = d x + e y + f.
    cv::Mat left(int(count), 3, CV_64F), right(int(count), 2, CV_64F), answer;
    for (int i = 0; i < count; ++i) {
        left.at<double>(i, 0) = here.at(i).x();
        left.at<double>(i, 1) = here.at(i).y();
        left.at<double>(i, 2) = 1.0;
        right.at<double>(i, 0) = there.at(i).x();
        right.at<double>(i, 1) = there.at(i).y();
    }
    // Points on one line say nothing about the direction across it.
    cv::Mat singular;
    cv::SVD::compute(left, singular);
    if (singular.at<double>(2) < 0.02 * singular.at<double>(0) || !cv::solve(left, right, answer, cv::DECOMP_SVD))
        return {};
    QVector<double> numbers;
    for (int line = 0; line < 2; ++line) {
        for (int i = 0; i < 3; ++i)
            numbers.append(answer.at<double>(i, line));
    }
    if (off) {
        for (int i = 0; i < count; ++i) {
            const double x = numbers.at(0) * here.at(i).x() + numbers.at(1) * here.at(i).y() + numbers.at(2);
            const double y = numbers.at(3) * here.at(i).x() + numbers.at(4) * here.at(i).y() + numbers.at(5);
            *off = std::max(*off, std::hypot(x - there.at(i).x(), y - there.at(i).y()));
        }
    }
    return numbers;
}

QVector<AnnoShape> ImagePairs::moved(const QVector<AnnoShape> &shapes, const QTransform &change, const QSize &to)
{
    QVector<AnnoShape> out;
    for (const AnnoShape &shape : shapes) {
        if (auto one = DatasetTransform::moved(shape, change, QSizeF(to), 0.3)) {
            one->setId(QUuid::createUuid().toString(QUuid::WithoutBraces));
            one->setTrackId(-1);
            out.append(*one);
        }
    }
    return out;
}

bool ImagePairs::saveOther(const Project &project, const PairRule &rule, const QString &file, int *images, QString *error, const std::function<bool(int, int)> &progress)
{
    *images = 0;
    if (rule.folder.isEmpty()) {
        *error = tr("The second images are in this project already.");
        return false;
    }
    const ImagePairs pairs(project, rule);
    if (!pairs.problem().isEmpty()) {
        *error = pairs.problem();
        return false;
    }
    const QDir root(rule.folder);
    ImportedDataset dataset;
    dataset.imageDirectory = root.absolutePath();
    dataset.keepReview = true;
    dataset.schema = project.labelSchema();
    dataset.imageClasses = project.imageClasses();
    for (int frame = 0; frame < project.frameCount(); ++frame) {
        if (progress && !progress(frame, project.frameCount())) {
            error->clear();
            return false;
        }
        const Partner partner = pairs.of(frame);
        if (partner.path.isEmpty())
            continue;
        const QString name = root.relativeFilePath(partner.path);
        QImageReader reader(partner.path);
        reader.setAutoTransform(true);
        QSize size = reader.size();
        if (reader.transformation() & QImageIOHandler::TransformationRotate90)
            size.transpose();
        const FrameAnnotations &stored = project.annotationsAt(frame);
        FrameAnnotations labels;
        labels.setImageSize(size);
        for (const AnnoShape &shape : moved(project.resolvedShapes(frame), transformFor(rule, project.frameSize(frame), size), size))
            labels.addShape(shape);
        labels.setImageClasses(stored.imageClasses());
        labels.setFields(stored.fields());
        labels.setTags(stored.tags());
        labels.setBoxesComplete(stored.boxesComplete());
        if (stored.isLeftOut())
            labels.setLeftOut(true, stored.leftOutWhy());
        dataset.imageFileNames << name;
        dataset.byFileName.insert(name, labels);
        if (const auto part = project.datasetSplit().frames.constFind(frame); part != project.datasetSplit().frames.constEnd())
            dataset.parts.insert(name, part.value());
        ++*images;
    }
    if (*images == 0) {
        *error = tr("None of the images has a second one there.");
        return false;
    }
    Project other;
    const IoReport applied = DatasetImporter::apply(other, dataset, true, false, true);
    if (!applied.ok) {
        *error = applied.error;
        return false;
    }
    return other.save(file, error);
}
