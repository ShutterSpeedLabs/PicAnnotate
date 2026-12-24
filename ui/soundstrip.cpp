#include "soundstrip.h"

#include "../core/soundproject.h"
#include "../core/fileio.h"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QSlider>
#include <QToolButton>
#include <QUrl>

#ifdef PICANNOTATE_WITH_MULTIMEDIA
#include <QAudioOutput>
#include <QMediaPlayer>
#endif

SoundStrip::SoundStrip(QWidget *parent)
    : QWidget(parent)
    , m_play(new QToolButton(this))
    , m_line(new QSlider(Qt::Horizontal, this))
    , m_time(new QLabel(this))
{
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->addWidget(m_play);
    row->addWidget(m_line, 1);
    row->addWidget(m_time);
    m_play->setText(tr("Listen"));
#ifdef PICANNOTATE_WITH_MULTIMEDIA
    m_player = new QMediaPlayer(this);
    m_output = new QAudioOutput(this);
    m_player->setAudioOutput(m_output);
    connect(m_play, &QToolButton::clicked, this, [this] {
        if (m_player->isPlaying()) {
            m_player->pause();
            return;
        }
        if (m_player->position() < m_from || (m_to >= 0 && m_player->position() >= m_to - 30))
            m_player->setPosition(m_from);
        m_player->play();
    });
    connect(m_player, &QMediaPlayer::playbackStateChanged, this, [this](QMediaPlayer::PlaybackState state) { m_play->setText(state == QMediaPlayer::PlayingState ? tr("Pause") : tr("Listen")); });
    connect(m_player, &QMediaPlayer::durationChanged, this, [this](qint64 all) {
        m_line->setRange(0, int((m_to >= 0 ? m_to : all) - m_from));
        m_time->setText(tr("%1 s").arg(m_line->maximum() / 1000.0, 0, 'f', 1));
    });
    connect(m_player, &QMediaPlayer::positionChanged, this, [this](qint64 at) {
        if (m_to >= 0 && at >= m_to && m_player->isPlaying())
            m_player->pause();
        const QSignalBlocker blocker(m_line);
        m_line->setValue(int(at - m_from));
    });
    connect(m_line, &QSlider::valueChanged, this, [this](int value) { m_player->setPosition(m_from + value); });
    connect(m_player, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error, const QString &text) { m_time->setText(text); });
#endif
    setSound(QString());
}

void SoundStrip::setSound(const QString &file, double from, double to)
{
    stop();
    m_from = qint64(from * 1000.0);
    m_to = to < 0.0 ? -1 : qint64(to * 1000.0);
    const bool there = !file.isEmpty() && m_player;
    m_play->setEnabled(there);
    m_line->setEnabled(there);
    m_time->setText(there ? QString() : m_player ? tr("no recording") : tr("this build cannot play sound"));
#ifdef PICANNOTATE_WITH_MULTIMEDIA
    m_player->setSource(file.isEmpty() ? QUrl() : QUrl::fromLocalFile(FileIO::localPath(file)));
    if (m_from > 0)
        m_player->setPosition(m_from);
#endif
}

void SoundStrip::stop()
{
#ifdef PICANNOTATE_WITH_MULTIMEDIA
    if (m_player)
        m_player->pause();
#endif
}

QString SoundStrip::besideImage(const QString &imagePath)
{
    if (imagePath.isEmpty())
        return QString();
    const QFileInfo image(imagePath);
    for (const QString &suffix : SoundProject::suffixes()) {
        const QString path = image.path() + QLatin1Char('/') + image.completeBaseName() + QLatin1Char('.') + suffix;
        if (QFileInfo::exists(path))
            return path;
    }
    return QString();
}

void SoundStrip::hideEvent(QHideEvent *event)
{
    stop();
    QWidget::hideEvent(event);
}
