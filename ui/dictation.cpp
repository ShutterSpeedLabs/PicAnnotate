#include "dictation.h"

#include "../io/soundsamples.h"

#include <QApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QTimer>

#ifdef PICANNOTATE_WITH_MULTIMEDIA
#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSource>
#include <QMediaDevices>
#if QT_CONFIG(permissions)
#include <QPermissions>
#endif
#endif

#include <algorithm>
#include <cmath>
#include <cstring>

Dictation::Dictation(QWidget *window)
    : QObject(window)
    , m_window(window)
    , m_server(new SpeechServer(this))
{
    qApp->installEventFilter(this);
}

bool Dictation::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
        const auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_F9 && key->modifiers() == Qt::NoModifier) {
            // Claimed first, then used once.
            if (event->type() == QEvent::ShortcutOverride)
                event->accept();
            else if (!key->isAutoRepeat() && qobject_cast<QWidget *>(watched))
                toggle();
            return true;
        }
    }
    return QObject::eventFilter(watched, event);
}

void Dictation::complain(const QString &text)
{
    emit problem(text);
    // Beside the field: a status bar may be behind the window that one looks at.
    m_field = m_field ? m_field.data() : QApplication::focusWidget();
    say(text);
    if (m_note)
        QTimer::singleShot(5000, m_note, &QObject::deleteLater);
}

Dictation::~Dictation()
{
    cancel();
}

bool Dictation::isAvailable()
{
#ifdef PICANNOTATE_WITH_MULTIMEDIA
    return true;
#else
    return false;
#endif
}

bool Dictation::isTextField(const QWidget *widget)
{
    if (const auto *line = qobject_cast<const QLineEdit *>(widget))
        return !line->isReadOnly() && line->echoMode() == QLineEdit::Normal;
    if (const auto *plain = qobject_cast<const QPlainTextEdit *>(widget))
        return !plain->isReadOnly();
    if (const auto *text = qobject_cast<const QTextEdit *>(widget))
        return !text->isReadOnly();
    return false;
}

bool Dictation::type(QWidget *field, const QString &words)
{
    QString said = words.simplified();
    if (said.isEmpty() || !isTextField(field))
        return false;
    const auto spaced = [&said](QChar before) { return !before.isNull() && !before.isSpace() && !QStringLiteral("([{\"'").contains(before) ? QLatin1Char(' ') + said : said; };
    if (auto *line = qobject_cast<QLineEdit *>(field)) {
        const int at = line->hasSelectedText() ? line->selectionStart() : line->cursorPosition();
        line->insert(spaced(at > 0 ? line->text().at(at - 1) : QChar()));
    } else if (auto *plain = qobject_cast<QPlainTextEdit *>(field)) {
        QTextCursor cursor = plain->textCursor();
        const int at = cursor.selectionStart();
        cursor.insertText(spaced(at > 0 ? plain->document()->characterAt(at - 1) : QChar()));
        plain->setTextCursor(cursor);
    } else if (auto *text = qobject_cast<QTextEdit *>(field)) {
        QTextCursor cursor = text->textCursor();
        const int at = cursor.selectionStart();
        cursor.insertText(spaced(at > 0 ? text->document()->characterAt(at - 1) : QChar()));
        text->setTextCursor(cursor);
    }
    return true;
}

void Dictation::say(const QString &text)
{
    if (text.isEmpty()) {
        delete m_note;
        return;
    }
    QWidget *window = m_field ? m_field->window() : m_window;
    if (!m_note || m_note->parentWidget() != window) {
        delete m_note;
        m_note = new QLabel(window);
        m_note->setStyleSheet(QStringLiteral("background: #b3352c; color: white; padding: 5px 10px; border-radius: 4px; font-weight: 600;"));
    }
    m_note->setText(text);
    m_note->adjustSize();
    QPoint at(12, window->height() - m_note->height() - 12);
    if (m_field) {
        at = m_field->mapTo(window, QPoint(0, m_field->height() + 4));
        at.setX(std::clamp(at.x(), 0, std::max(0, window->width() - m_note->width())));
        at.setY(std::clamp(at.y(), 0, std::max(0, window->height() - m_note->height())));
    }
    m_note->move(at);
    m_note->show();
    m_note->raise();
}

void Dictation::toggle()
{
    if (m_listening) {
        end();
        return;
    }
    if (m_waiting) {
        cancel();
        return;
    }
    QWidget *field = QApplication::focusWidget();
    if (!isTextField(field)) {
        complain(tr("Click into a text field first, then press F9 and speak."));
        return;
    }
    if (!isAvailable()) {
        complain(tr("This build cannot use the microphone: it was made without Qt Multimedia."));
        return;
    }
    if (!SpeechServer::Settings::saved().isReady()) {
        emit setupWanted();
        return;
    }
    begin(field);
}

void Dictation::cancel()
{
#ifdef PICANNOTATE_WITH_MULTIMEDIA
    if (m_source) {
        m_source->stop();
        delete m_source;
        m_source = nullptr;
    }
#endif
    m_stream = nullptr;
    m_server->stop();
    m_raw.clear();
    m_listening = m_waiting = false;
    say(QString());
}

void Dictation::begin(QWidget *field)
{
#ifdef PICANNOTATE_WITH_MULTIMEDIA
#if QT_CONFIG(permissions)
    const QMicrophonePermission microphone;
    switch (qApp->checkPermission(microphone)) {
    case Qt::PermissionStatus::Undetermined:
        qApp->requestPermission(microphone, this, [this, field = QPointer<QWidget>(field)](const QPermission &permission) {
            if (permission.status() == Qt::PermissionStatus::Granted && field)
                begin(field);
        });
        return;
    case Qt::PermissionStatus::Denied:
        complain(tr("The system does not let this program use the microphone. Change that in its privacy settings."));
        return;
    case Qt::PermissionStatus::Granted:
        break;
    }
#endif
    const QAudioDevice device = QMediaDevices::defaultAudioInput();
    if (device.isNull()) {
        complain(tr("There is no microphone."));
        return;
    }
    QAudioFormat format;
    format.setSampleRate(SoundSamples::kRate);
    format.setChannelCount(1);
    format.setSampleFormat(QAudioFormat::Int16);
    if (!device.isFormatSupported(format)) {
        format = device.preferredFormat();
        format.setSampleFormat(QAudioFormat::Int16);
        if (!device.isFormatSupported(format))
            format.setSampleFormat(QAudioFormat::Float);
    }
    m_rate = format.sampleRate();
    m_channels = format.channelCount();
    m_floats = format.sampleFormat() == QAudioFormat::Float;
    m_field = field;
    m_raw.clear();
    m_source = new QAudioSource(device, format, this);
    m_stream = m_source->start();
    if (!m_stream) {
        cancel();
        complain(tr("The microphone cannot be used now."));
        return;
    }
    connect(m_stream, &QIODevice::readyRead, this, [this] {
        m_raw += m_stream->readAll();
        const int seconds = int(m_clock.elapsed() / 1000);
        say(tr("Listening %1:%2. F9 ends.").arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0')));
        // Somebody has forgotten it. Not from here: end() deletes the source, and this is its
        // own stream that is still speaking.
        if (seconds > 300)
            QMetaObject::invokeMethod(this, [this] { if (m_listening) end(); }, Qt::QueuedConnection);
    });
    m_listening = true;
    m_clock.start();
    say(tr("Listening. F9 ends."));
#else
    Q_UNUSED(field);
#endif
}

void Dictation::end()
{
    if (m_stream)
        m_raw += m_stream->readAll();
    QVector<qint16> values;
    if (m_floats) {
        values.resize(m_raw.size() / 4);
        for (qsizetype i = 0; i < values.size(); ++i) {
            float value = 0.0f;
            std::memcpy(&value, m_raw.constData() + 4 * i, 4);
            values[i] = qint16(std::clamp(std::lround(value * 32767.0f), -32768l, 32767l));
        }
    } else {
        values.resize(m_raw.size() / 2);
        std::memcpy(values.data(), m_raw.constData(), size_t(values.size()) * 2);
    }
    const QPointer<QWidget> field = m_field;
    cancel();
    m_field = field;
    SoundSamples samples;
    double position = 0.0;
    SoundSamples::append(&samples.values, values.constData(), values.size() / std::max(1, m_channels), std::max(1, m_channels), m_rate, &position);
    if (samples.seconds() < 0.3)
        return;
    m_waiting = true;
    say(tr("Writing it down..."));
    const SpeechServer::Settings settings = SpeechServer::Settings::saved();
    m_server->listen(settings, settings.model, samples.wav(), [this](const SpeechServer::Answer &answer) {
        m_waiting = false;
        say(QString());
        if (!answer.ok())
            complain(answer.error);
        else if (answer.text.isEmpty())
            complain(tr("Nothing was understood."));
        else if (m_field)
            type(m_field, answer.text);
    });
}
