#include "mediapanel.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace {

const QColor kDraftColor(0xf0, 0xb9, 0x5a);
constexpr int kIdRole = Qt::UserRole;

} // namespace

MediaPanel::MediaPanel(QWidget *parent)
    : QWidget(parent)
    , m_list(new QListWidget(this))
    , m_addClip(new QPushButton(tr("Clip Chat"), this))
    , m_addImages(new QPushButton(tr("Image Chat"), this))
    , m_addEvent(new QPushButton(tr("Event"), this))
    , m_remove(new QPushButton(tr("Remove"), this))
    , m_editor(new QWidget(this))
    , m_spanRow(new QWidget(m_editor))
    , m_from(new QSpinBox(m_spanRow))
    , m_to(new QSpinBox(m_spanRow))
    , m_fromHere(new QPushButton(tr("Here"), m_spanRow))
    , m_toHere(new QPushButton(tr("Here"), m_spanRow))
    , m_spanTime(new QLabel(m_editor))
    , m_imagesRow(new QWidget(m_editor))
    , m_images(new QLabel(m_imagesRow))
    , m_addThis(new QPushButton(tr("Add This Image"), m_imagesRow))
    , m_dropLast(new QPushButton(tr("Drop Last"), m_imagesRow))
    , m_turns(new QTableWidget(m_editor))
    , m_addTurn(new QPushButton(tr("Add Question"), m_editor))
    , m_removeTurn(new QPushButton(tr("Remove Question"), m_editor))
    , m_turnButtons(new QWidget(m_editor))
    , m_text(new QLineEdit(m_editor))
    , m_language(new QComboBox(m_editor))
    , m_origin(new QLabel(m_editor))
    , m_accept(new QPushButton(tr("Accept"), m_editor))
    , m_eventsComplete(new QCheckBox(tr("All events of these kinds are marked"), this))
    , m_rateRow(new QWidget(this))
    , m_rate(new QDoubleSpinBox(m_rateRow))
    , m_hint(new QLabel(this))
{
    m_addClip->setToolTip(tr("Questions about a stretch of the video, beginning at the frame shown"));
    m_addImages->setToolTip(tr("Questions about several images, or a longer chat about the one shown"));
    m_addEvent->setToolTip(tr("Something that happens, with its beginning and end. Questions about when and what are made "
                              "from it."));
    m_eventsComplete->setToolTip(tr("Then the model is also asked for everything that happens, and for things that do not"));
    m_fromHere->setToolTip(tr("Begin at the frame shown"));
    m_toHere->setToolTip(tr("End at the frame shown"));
    m_text->setPlaceholderText(tr("What happens, such as: a man crosses the street"));
    m_list->setMinimumHeight(60);
    m_hint->setWordWrap(true);
    m_hint->setStyleSheet(QStringLiteral("color: gray;"));
    m_origin->setWordWrap(true);
    m_origin->setStyleSheet(QStringLiteral("color: %1;").arg(kDraftColor.name()));
    m_images->setWordWrap(true);
    m_spanTime->setStyleSheet(QStringLiteral("color: gray;"));

    m_turns->setColumnCount(2);
    m_turns->setHorizontalHeaderLabels({tr("Question"), tr("Answer")});
    m_turns->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_turns->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_turns->verticalHeader()->setMinimumSectionSize(28);
    m_turns->setWordWrap(true);
    m_turns->setMinimumHeight(90);
    m_turns->setToolTip(tr("Click to write. Later questions may refer to what was said before."));
    // A cell that is only selected would leave the keys to the window, where most
    // letters are shortcuts.
    m_turns->setEditTriggers(QAbstractItemView::AllEditTriggers);
    m_language->addItem(tr("English"), QStringLiteral("en"));
    m_language->addItem(tr("Hindi"), QStringLiteral("hi"));
    m_rate->setRange(0.0, 240.0);
    m_rate->setDecimals(2);
    m_rate->setSpecialValueText(tr("no video"));
    m_rate->setToolTip(tr("For a folder with the frames of a video: how many of them make a second"));

    auto *addRow = new QHBoxLayout;
    addRow->addWidget(new QLabel(tr("Add:"), this));
    addRow->addWidget(m_addClip);
    addRow->addWidget(m_addImages);
    addRow->addWidget(m_addEvent);
    addRow->addStretch();
    addRow->addWidget(m_remove);

    auto *spanLayout = new QHBoxLayout(m_spanRow);
    spanLayout->setContentsMargins(0, 0, 0, 0);
    spanLayout->addWidget(new QLabel(tr("From:"), m_spanRow));
    spanLayout->addWidget(m_from, 1);
    spanLayout->addWidget(m_fromHere);
    spanLayout->addWidget(new QLabel(tr("to:"), m_spanRow));
    spanLayout->addWidget(m_to, 1);
    spanLayout->addWidget(m_toHere);
    auto *imagesLayout = new QHBoxLayout(m_imagesRow);
    imagesLayout->setContentsMargins(0, 0, 0, 0);
    imagesLayout->addWidget(m_images, 1);
    imagesLayout->addWidget(m_addThis);
    imagesLayout->addWidget(m_dropLast);
    auto *turnLayout = new QHBoxLayout(m_turnButtons);
    turnLayout->setContentsMargins(0, 0, 0, 0);
    turnLayout->addWidget(m_addTurn);
    turnLayout->addWidget(m_removeTurn);
    turnLayout->addStretch();
    auto *lastRow = new QHBoxLayout;
    lastRow->addWidget(new QLabel(tr("Language:"), m_editor));
    lastRow->addWidget(m_language);
    lastRow->addWidget(m_origin, 1);
    lastRow->addWidget(m_accept);
    auto *editorLayout = new QVBoxLayout(m_editor);
    editorLayout->setContentsMargins(0, 0, 0, 0);
    editorLayout->addWidget(m_spanRow);
    editorLayout->addWidget(m_spanTime);
    editorLayout->addWidget(m_imagesRow);
    editorLayout->addWidget(m_turns, 1);
    editorLayout->addWidget(m_turnButtons);
    editorLayout->addWidget(m_text);
    editorLayout->addLayout(lastRow);
    auto *rateLayout = new QHBoxLayout(m_rateRow);
    rateLayout->setContentsMargins(0, 0, 0, 0);
    rateLayout->addWidget(new QLabel(tr("Images per second:"), m_rateRow));
    rateLayout->addWidget(m_rate);
    rateLayout->addStretch();

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(addRow);
    layout->addWidget(m_list, 1);
    layout->addWidget(m_editor, 2);
    layout->addWidget(m_eventsComplete);
    layout->addWidget(m_rateRow);
    layout->addWidget(m_hint);

    connect(m_addClip, &QPushButton::clicked, this, [this] { addChat(true); });
    connect(m_addImages, &QPushButton::clicked, this, [this] { addChat(false); });
    connect(m_addEvent, &QPushButton::clicked, this, &MediaPanel::addEvent);
    connect(m_remove, &QPushButton::clicked, this, &MediaPanel::removeEntry);
    connect(m_list, &QListWidget::currentRowChanged, this, [this] {
        if (!m_updating)
            showEntry();
    });
    connect(m_list, &QListWidget::itemClicked, this, [this] {
        const Entry entry = current();
        if (entry.index < 0)
            return;
        const int frame = entry.isEvent ? m_media.events.at(entry.index).from
                          : m_media.conversations.at(entry.index).kind == Conversation::Kind::Clip
                              ? m_media.conversations.at(entry.index).from
                              : m_media.conversations.at(entry.index).frames.value(0, -1);
        if (frame >= 0)
            emit frameRequested(frame);
    });
    for (QSpinBox *box : {m_from, m_to}) {
        box->setKeyboardTracking(false);
        connect(box, &QSpinBox::valueChanged, this, &MediaPanel::changeSpan);
    }
    connect(m_fromHere, &QPushButton::clicked, this, [this] { m_from->setValue(m_source.current + 1); });
    connect(m_toHere, &QPushButton::clicked, this, [this] { m_to->setValue(m_source.current + 1); });
    connect(m_addThis, &QPushButton::clicked, this, [this] { changeImages(true); });
    connect(m_dropLast, &QPushButton::clicked, this, [this] { changeImages(false); });
    connect(m_turns, &QTableWidget::itemChanged, this, &MediaPanel::changeTurns);
    connect(m_addTurn, &QPushButton::clicked, this, [this] {
        const int row = m_turns->rowCount();
        {
            const QSignalBlocker quiet(m_turns);
            m_turns->insertRow(row);
            m_turns->setItem(row, 0, new QTableWidgetItem);
            m_turns->setItem(row, 1, new QTableWidgetItem);
        }
        writeIn(row, 0);
    });
    connect(m_removeTurn, &QPushButton::clicked, this, [this] {
        if (m_turns->currentRow() < 0)
            return;
        m_turns->removeRow(m_turns->currentRow());
        changeTurns();
    });
    connect(m_text, &QLineEdit::editingFinished, this, &MediaPanel::changeText);
    connect(m_language, &QComboBox::currentIndexChanged, this, &MediaPanel::changeLanguage);
    connect(m_accept, &QPushButton::clicked, this, &MediaPanel::accept);
    connect(m_eventsComplete, &QCheckBox::toggled, this, [this](bool on) {
        if (m_updating)
            return;
        m_media.eventsComplete = on;
        change(on ? tr("All events marked") : tr("Not all events marked"));
    });
    connect(m_rate, &QDoubleSpinBox::editingFinished, this, [this] {
        if (m_updating || qFuzzyCompare(m_media.imagesPerSecond + 1.0, m_rate->value() + 1.0))
            return;
        m_media.imagesPerSecond = m_rate->value();
        change(tr("Images per second"));
    });
    setContents(Source(), MediaTexts());
}

QString MediaPanel::timeOf(int frame) const
{
    if (m_source.rate <= 0.0)
        return tr("image %1").arg(frame + 1);
    const double seconds = frame / m_source.rate;
    return QStringLiteral("%1:%2").arg(int(seconds) / 60).arg(seconds - int(seconds) / 60 * 60, 4, 'f', 1, QLatin1Char('0'));
}

QString MediaPanel::titleOf(const Conversation &c) const
{
    QString where;
    if (c.kind == Conversation::Kind::Clip)
        where = tr("Clip %1 to %2").arg(timeOf(c.from), timeOf(c.to));
    else
        where = c.frames.size() == 1 ? tr("Image %1").arg(c.frames.first() + 1) : tr("%n images", nullptr, int(c.frames.size()));
    QString said = c.turns.isEmpty() ? QString() : c.turns.first().question.simplified();
    if (said.isEmpty())
        said = tr("(no question yet)");
    if (said.size() > 40)
        said = said.left(39) + QChar(0x2026);
    if (c.turns.size() > 1)
        said += tr(" and %n more", nullptr, int(c.turns.size()) - 1);
    return QStringLiteral("%1:  %2").arg(where, said);
}

QString MediaPanel::titleOf(const TimedEvent &event) const
{
    return tr("Event %1 to %2:  %3").arg(timeOf(event.from), timeOf(event.to),
                                         event.isEmpty() ? tr("(not described yet)") : event.text.simplified());
}

void MediaPanel::setContents(const Source &source, const MediaTexts &media)
{
    const bool same = media == m_media && source.frames == m_source.frames && source.rate == m_source.rate
                      && source.video == m_source.video && m_list->count() == media.conversations.size() + media.events.size();
    m_source = source;
    m_media = media;
    m_updating = true;
    const bool open = source.frames > 0;
    m_addImages->setEnabled(open);
    m_addClip->setEnabled(open && source.rate > 0.0);
    m_addEvent->setEnabled(open && source.rate > 0.0);
    m_rateRow->setVisible(open && !source.video);
    m_rate->setValue(media.imagesPerSecond);
    m_eventsComplete->setVisible(!media.events.isEmpty());
    m_eventsComplete->setChecked(media.eventsComplete);
    for (QSpinBox *box : {m_from, m_to})
        box->setRange(1, std::max(1, source.frames));
    m_hint->setText(!open ? tr("Open images or a video first.")
                    : source.rate <= 0.0 ? tr("Clips and events need a video, or a folder with the frames of one and their number "
                                              "per second.")
                                         : QString());
    m_hint->setVisible(!m_hint->text().isEmpty());
    m_updating = false;
    if (!same)
        rebuildList();
}

void MediaPanel::setCurrentFrame(int frame)
{
    m_source.current = frame;
}

void MediaPanel::rebuildList(const QString &selectId)
{
    const QString keep = !selectId.isEmpty() ? selectId
                         : m_list->currentItem() ? m_list->currentItem()->data(kIdRole).toString() : QString();
    m_updating = true;
    m_list->clear();
    const auto add = [this](const QString &title, const QString &id, const TextOrigin &origin) {
        auto *item = new QListWidgetItem(title, m_list);
        item->setData(kIdRole, id);
        item->setToolTip(title);
        if (origin.isDraft())
            item->setForeground(kDraftColor);
        return item;
    };
    QListWidgetItem *selected = nullptr;
    for (const Conversation &c : std::as_const(m_media.conversations)) {
        QListWidgetItem *item = add(titleOf(c), c.id, c.origin);
        selected = c.id == keep ? item : selected;
    }
    for (const TimedEvent &event : std::as_const(m_media.events)) {
        QListWidgetItem *item = add(titleOf(event), event.id, event.origin);
        selected = event.id == keep ? item : selected;
    }
    if (!selected && m_list->count() > 0)
        selected = m_list->item(0);
    m_list->setCurrentItem(selected);
    m_updating = false;
    showEntry();
}

MediaPanel::Entry MediaPanel::current() const
{
    Entry entry;
    if (!m_list->currentItem())
        return entry;
    const QString id = m_list->currentItem()->data(kIdRole).toString();
    entry.index = m_media.indexOfConversation(id);
    if (entry.index < 0) {
        entry.index = m_media.indexOfEvent(id);
        entry.isEvent = entry.index >= 0;
    }
    return entry;
}

void MediaPanel::showEntry()
{
    m_updating = true;
    const Entry entry = current();
    m_editor->setVisible(entry.index >= 0);
    m_remove->setEnabled(entry.index >= 0);
    if (entry.index >= 0) {
        const Conversation *chat = entry.isEvent ? nullptr : &m_media.conversations.at(entry.index);
        const TimedEvent *event = entry.isEvent ? &m_media.events.at(entry.index) : nullptr;
        const bool span = event || chat->kind == Conversation::Kind::Clip;
        m_spanRow->setVisible(span);
        m_spanTime->setVisible(span);
        m_imagesRow->setVisible(!span);
        m_turns->setVisible(chat != nullptr);
        m_turnButtons->setVisible(chat != nullptr);
        m_text->setVisible(event != nullptr);
        if (span) {
            const int from = event ? event->from : chat->from, to = event ? event->to : chat->to;
            m_from->setValue(from + 1);
            m_to->setValue(to + 1);
            m_spanTime->setText(m_source.rate > 0.0 ? tr("%1 to %2, %3 seconds").arg(timeOf(from), timeOf(to))
                                                          .arg((to - from) / m_source.rate, 0, 'f', 1)
                                                    : QString());
        } else {
            QStringList numbers;
            for (int frame : chat->frames)
                numbers << QString::number(frame + 1);
            m_images->setText(tr("Images: %1").arg(numbers.join(QStringLiteral(", "))));
            m_dropLast->setEnabled(chat->frames.size() > 1);
        }
        if (chat) {
            m_turns->setRowCount(int(chat->turns.size()));
            for (int row = 0; row < chat->turns.size(); ++row) {
                m_turns->setItem(row, 0, new QTableWidgetItem(chat->turns.at(row).question));
                m_turns->setItem(row, 1, new QTableWidgetItem(chat->turns.at(row).answer));
            }
        } else {
            m_text->setText(event->text);
        }
        const TextOrigin &origin = chat ? chat->origin : event->origin;
        const QString language = chat ? chat->language : event->language;
        if (m_language->findData(language) < 0)
            m_language->addItem(languageDisplayName(language), language);
        m_language->setCurrentIndex(m_language->findData(language));
        m_origin->setText(origin.isDraft() ? tr("Written by %1, not reviewed yet.").arg(origin.model.isEmpty() ? tr("a model")
                                                                                                                : origin.model)
                                           : QString());
        m_accept->setVisible(origin.isDraft());
    }
    m_updating = false;
}

void MediaPanel::change(const QString &undoText)
{
    emit mediaEdited(m_media, undoText);
}

void MediaPanel::addChat(bool clip)
{
    commitPending();
    const int here = std::max(0, m_source.current);
    // Five seconds to begin with; the ends are moved to where they belong.
    Conversation c = clip ? Conversation::aboutClip(here, std::min(m_source.frames - 1, here + int(5 * m_source.rate)))
                          : Conversation::aboutImages({here});
    c.turns.append({clip ? tr("What happens in the video?") : QString(), QString()});
    m_media.conversations.append(c);
    m_media.conversations.last().language = m_language->currentData().toString();
    rebuildList(c.id);
    change(clip ? tr("Add clip chat") : tr("Add image chat"));
    writeIn(0, clip ? 1 : 0);
    emit typingStarted(m_turns);
}

void MediaPanel::writeIn(int row, int column)
{
    m_turns->setCurrentCell(row, column);   // opens it, where it is not the current one already
    if (!m_turns->viewport()->findChild<QLineEdit *>())
        m_turns->editItem(m_turns->item(row, column));
}

void MediaPanel::addEvent()
{
    commitPending();
    const int here = std::max(0, m_source.current);
    TimedEvent event = TimedEvent::between(here, std::min(m_source.frames - 1, here + int(2 * m_source.rate)));
    event.language = m_language->currentData().toString();
    m_media.events.append(event);
    rebuildList(event.id);
    change(tr("Add event"));
    m_text->setFocus();
    emit typingStarted(m_text);
}

void MediaPanel::removeEntry()
{
    const Entry entry = current();
    if (entry.index < 0)
        return;
    if (entry.isEvent)
        m_media.events.removeAt(entry.index);
    else
        m_media.conversations.removeAt(entry.index);
    rebuildList();
    change(entry.isEvent ? tr("Remove event") : tr("Remove chat"));
}

void MediaPanel::changeSpan()
{
    const Entry entry = current();
    if (m_updating || entry.index < 0)
        return;
    int from = m_from->value() - 1, to = m_to->value() - 1;
    // The end that was moved wins over the other.
    if (from > to)
        (sender() == m_from ? to : from) = sender() == m_from ? from : to;
    const QString id = m_list->currentItem()->data(kIdRole).toString();
    if (entry.isEvent) {
        m_media.events[entry.index].from = from;
        m_media.events[entry.index].to = to;
    } else {
        m_media.conversations[entry.index].from = from;
        m_media.conversations[entry.index].to = to;
    }
    rebuildList(id);
    change(tr("Move the ends"));
}

void MediaPanel::changeImages(bool add)
{
    const Entry entry = current();
    if (entry.index < 0 || entry.isEvent)
        return;
    QList<int> &frames = m_media.conversations[entry.index].frames;
    if (add) {
        if (m_source.current < 0 || frames.contains(m_source.current))
            return;
        frames.append(m_source.current);
    } else if (frames.size() > 1) {
        frames.removeLast();
    }
    rebuildList(m_media.conversations.at(entry.index).id);
    change(tr("Images of a chat"));
}

void MediaPanel::changeTurns()
{
    const Entry entry = current();
    if (m_updating || entry.index < 0 || entry.isEvent)
        return;
    QVector<Conversation::Turn> turns;
    for (int row = 0; row < m_turns->rowCount(); ++row) {
        const QTableWidgetItem *question = m_turns->item(row, 0), *answer = m_turns->item(row, 1);
        turns.append({question ? question->text().trimmed() : QString(), answer ? answer->text().trimmed() : QString()});
    }
    Conversation &c = m_media.conversations[entry.index];
    if (c.turns == turns)
        return;
    c.turns = turns;
    c.origin.reviewed = true;   // a correction is a review
    m_list->currentItem()->setText(titleOf(c));
    m_list->currentItem()->setForeground(QBrush());
    m_origin->clear();
    m_accept->hide();
    change(tr("Edit chat"));
}

void MediaPanel::changeText()
{
    const Entry entry = current();
    if (m_updating || entry.index < 0 || !entry.isEvent)
        return;
    TimedEvent &event = m_media.events[entry.index];
    const QString text = m_text->text().trimmed();
    if (event.text == text)
        return;
    event.text = text;
    event.origin.reviewed = true;
    m_list->currentItem()->setText(titleOf(event));
    m_list->currentItem()->setForeground(QBrush());
    change(tr("Describe event"));
}

void MediaPanel::changeLanguage()
{
    const Entry entry = current();
    if (m_updating || entry.index < 0)
        return;
    const QString language = m_language->currentData().toString();
    if (entry.isEvent)
        m_media.events[entry.index].language = language;
    else
        m_media.conversations[entry.index].language = language;
    change(tr("Language"));
}

void MediaPanel::accept()
{
    commitPending();
    const Entry entry = current();
    if (entry.index < 0)
        return;
    const QString id = m_list->currentItem()->data(kIdRole).toString();
    (entry.isEvent ? m_media.events[entry.index].origin : m_media.conversations[entry.index].origin).reviewed = true;
    rebuildList(id);
    change(tr("Accept draft"));
}

void MediaPanel::commitPending()
{
    // A cell being written in is stored when it loses the focus, which it does not
    // have while another program is in front, such as an agent's.
    if (auto *cell = m_turns->viewport()->findChild<QLineEdit *>()) {
        QMetaObject::invokeMethod(m_turns, "commitData", Qt::DirectConnection, Q_ARG(QWidget *, cell));
        cell->clearFocus();
    }
    changeText();   // does nothing where nothing was typed
}
