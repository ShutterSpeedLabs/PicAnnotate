#include "videosdialog.h"

#include "theme.h"

#include "../core/fileio.h"
#include "../core/naturalorder.h"
#include "../core/project.h"
#include "../remote/remotedisk.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

#include <opencv2/videoio.hpp>

VideoList::VideoList(QWidget *parent)
    : QWidget(parent)
    , m_about(new QLabel(this))
    , m_list(new QListWidget(this))
{
    m_list->setObjectName(QStringLiteral("videoList"));
    m_about->setWordWrap(true);
    m_list->setToolTip(tr("Double-click opens a video. Those with a tick have labels."));
    auto *next = new QPushButton(tr("Next Without Labels"), this);
    next->setObjectName(QStringLiteral("videoNext"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_about);
    layout->addWidget(m_list, 1);
    layout->addWidget(next);
    connect(m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) { emit wanted(item->data(Qt::UserRole).toString()); });
    connect(next, &QPushButton::clicked, this, [this] {
        refresh();
        if (const QString one = first(); one != m_current && projectOf(one).isEmpty())
            emit wanted(one);
        else
            m_about->setText(tr("Every video has labels."));
    });
}

QStringList VideoList::suffixes() { return {"mp4", "avi", "mov", "mkv", "webm", "m4v", "wmv", "mpg", "mpeg"}; }

QStringList VideoList::videosIn(const QString &folder)
{
    QStringList found;
    QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (suffixes().contains(QFileInfo(path).suffix().toLower()))
            found << path;
    }
    NaturalOrder::sort(&found);
    return found;
}

QString VideoList::projectNameFor(const QString &video)
{
    const QFileInfo info(video);
    return info.absolutePath() + QLatin1Char('/') + info.completeBaseName() + QStringLiteral(".json");
}

QString VideoList::projectOf(const QString &video)
{
    const QString file = projectNameFor(video);
    if (!QFileInfo::exists(file) || !Project::isProjectFile(file))
        return {};
    // Another file may be called so by chance.
    bool isVideo = false;
    const QString about = Project::sourceIn(file, &isVideo);
    return isVideo && QFileInfo(about).fileName().compare(QFileInfo(video).fileName(), Qt::CaseInsensitive) == 0 ? file : QString();
}

void VideoList::setFolder(const QString &folder, const QStringList &videos)
{
    m_folder = folder;
    m_videos = videos;
    m_current.clear();
    refresh();
}

void VideoList::setCurrent(const QString &video)
{
    m_current.clear();
    for (const QString &one : std::as_const(m_videos)) {
        if (QFileInfo(one) == QFileInfo(video))
            m_current = one;
    }
    refresh();
}

void VideoList::refresh()
{
    m_list->clear();
    int labelled = 0;
    for (const QString &video : std::as_const(m_videos)) {
        const bool done = !projectOf(video).isEmpty();
        labelled += done;
        auto *item = new QListWidgetItem((done ? QStringLiteral("\u2713 ") : QStringLiteral("    ")) + QDir(m_folder).relativeFilePath(video), m_list);
        item->setData(Qt::UserRole, video);
        if (video == m_current)
            m_list->setCurrentItem(item);
    }
    m_about->setText(tr("%1 videos, %2 with labels").arg(m_videos.size()).arg(labelled));
}

QString VideoList::first() const
{
    for (const QString &video : m_videos) {
        if (projectOf(video).isEmpty() && video != m_current)
            return video;
    }
    return m_videos.value(0);
}

VideosDialog::Advice VideosDialog::advice(int videos, double seconds)
{
    if (videos <= 3 || (seconds > 0.0 && seconds <= 600.0))
        return {true, tr("These are few or short: following objects through them gives a label on every frame for little work.")};
    return {false, tr("That is a lot of film. A few images of each video, without blurred ones and those that are nearly the same, teach a detector more for the same work.")};
}

VideosDialog::VideosDialog(const QString &folder, const QStringList &videos, QWidget *parent)
    : QDialog(parent)
    , m_keep(new QRadioButton(tr("Keep them as videos"), this))
    , m_images(new QRadioButton(tr("Take images out of them"), this))
{
    setObjectName(QStringLiteral("videosDialog"));
    setWindowTitle(tr("A Folder of Videos"));
    // How long they are, from the heads of the files; on another computer that would take a while.
    double seconds = 0.0;
    bool known = !RemoteDisk::isRemote(folder) && videos.size() <= 60;
    for (const QString &video : videos) {
        if (!known)
            break;
        cv::VideoCapture capture(FileIO::narrowPath(video));
        const double rate = capture.isOpened() ? capture.get(cv::CAP_PROP_FPS) : 0.0;
        const double frames = capture.isOpened() ? capture.get(cv::CAP_PROP_FRAME_COUNT) : 0.0;
        if (rate > 0.1 && frames > 0.0)
            seconds += frames / rate;
    }
    known = known && seconds > 0.0;
    const Advice best = advice(int(videos.size()), known ? seconds : 0.0);

    QString about = tr("%1 has %n video(s) and no images.", nullptr, int(videos.size())).arg(RemoteDisk::shown(folder));
    if (known)
        about += QLatin1Char(' ') + (seconds < 90 ? tr("Together they are %1 seconds long.").arg(int(seconds + 0.5)) : tr("Together they are %1 minutes long.").arg(int(seconds / 60 + 0.5)));
    auto *intro = new QLabel(about, this);
    intro->setWordWrap(true);
    const auto note = [this](const QString &text) {
        auto *label = new QLabel(text, this);
        label->setWordWrap(true);
        label->setContentsMargins(24, 0, 0, 6);
        label->setStyleSheet(QStringLiteral("color: %1;").arg(Theme::Color::muted().name()));
        return label;
    };
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addSpacing(8);
    layout->addWidget(m_keep);
    layout->addWidget(note(tr("Objects are followed through time and keep their number. Each video has a project of its own beside it, and a list leads from one to the next.")));
    layout->addWidget(m_images);
    layout->addWidget(note(tr("Every so many frames become images in a new folder that you choose. Best for detectors such as YOLO; needs room on the disk.")));
    (best.keep ? m_keep : m_images)->setChecked(true);
    (best.keep ? m_keep : m_images)->setText((best.keep ? m_keep : m_images)->text() + tr(" (suggested)"));
    auto *why = new QLabel(best.why, this);
    why->setWordWrap(true);
    layout->addWidget(why);
    layout->addStretch(1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Go On"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    resize(500, sizeHint().height());
}

bool VideosDialog::keepsVideos() const { return m_keep->isChecked(); }
