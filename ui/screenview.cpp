#include "screenview.h"

#include "imagepane.h"
#include "soundstrip.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QDateEdit>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numeric>
#include <random>

// ---- a stretch of video ---------------------------------------------------------------------

ClipPlayer::ClipPlayer(QWidget *parent)
    : QWidget(parent)
    , m_pane(new ImagePane(this))
    , m_slider(new QSlider(Qt::Horizontal, this))
    , m_play(new QToolButton(this))
    , m_time(new QLabel(this))
    , m_timer(new QTimer(this))
{
    m_play->setText(tr("Play"));
    m_play->setCheckable(true);
    m_play->setToolTip(tr("Space"));
    auto *row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->addWidget(m_play);
    row->addWidget(m_slider, 1);
    row->addWidget(m_time);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_pane, 1);
    layout->addLayout(row);
    connect(m_slider, &QSlider::valueChanged, this, &ClipPlayer::showFrame);
    connect(m_play, &QToolButton::toggled, this, [this](bool on) {
        m_play->setText(on ? tr("Pause") : tr("Play"));
        if (on) {
            if (m_slider->value() >= m_slider->maximum())
                m_slider->setValue(0);
            m_timer->start(std::max(10, int(std::lround(1000.0 / std::max(1.0, m_rate)))));
        } else {
            m_timer->stop();
        }
    });
    connect(m_timer, &QTimer::timeout, this, [this] {
        if (m_slider->value() >= m_slider->maximum())
            m_play->setChecked(false);
        else
            m_slider->setValue(m_slider->value() + 1);
    });
}

void ClipPlayer::setClip(int from, int to, double rate, const std::function<QImage(int)> &frameAt)
{
    stop();
    m_from = from;
    m_rate = rate > 0.0 ? rate : 2.0;
    m_frameAt = frameAt;
    if (from < 0 || !frameAt) {
        m_pane->setMessage(tr("There is no video here."));
        m_slider->setEnabled(false);
        m_play->setEnabled(false);
        return;
    }
    m_slider->setEnabled(true);
    m_play->setEnabled(to > from);
    {
        const QSignalBlocker blocker(m_slider);
        m_slider->setRange(0, std::max(0, to - from));
        m_slider->setValue(0);
    }
    showFrame(0);
}

void ClipPlayer::showFrame(int offset)
{
    if (!m_frameAt || m_from < 0)
        return;
    m_pane->setImage(m_frameAt(m_from + offset));
    const double seconds = offset / m_rate, all = (m_slider->maximum() + 1) / m_rate;
    m_time->setText(QStringLiteral("%1 / %2 s").arg(seconds, 0, 'f', 1).arg(all, 0, 'f', 1));
}

void ClipPlayer::stop()
{
    m_play->setChecked(false);
}

bool ClipPlayer::isPlaying() const
{
    return m_play->isChecked();
}

int ClipPlayer::current() const
{
    return m_from + m_slider->value();
}

void ClipPlayer::hideEvent(QHideEvent *event)
{
    stop();
    QWidget::hideEvent(event);
}

// ---- the screen ------------------------------------------------------------------------------------

ScreenView::ScreenView(const Screen &screen, QWidget *parent)
    : QWidget(parent)
    , m_screen(screen)
    , m_grid(new QGridLayout(this))
{
    m_grid->setSpacing(8);
    for (int column = 0; column < Screen::kColumns; ++column)
        m_grid->setColumnStretch(column, 1);
    for (int row = 0; row < screen.rows(); ++row)
        m_grid->setRowStretch(row, 1);
    for (const ScreenPart &part : screen.parts) {
        const Built built = build(part);
        m_grid->addWidget(built.box, part.cells.y(), part.cells.x(), part.cells.height(), part.cells.width());
        m_parts.append(built);
    }
    updateShown();
}

void ScreenView::note()
{
    if (m_quiet)
        return;
    updateShown();
    emit changed();
}

ScreenView::Built ScreenView::build(const ScreenPart &part)
{
    using Kind = ScreenPart::Kind;
    Built built;
    built.part = part;
    auto *box = new QWidget(this);
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(3);
    built.box = box;
    if (part.asks() && !part.title.isEmpty()) {
        auto *title = new QLabel(part.required ? part.title + QStringLiteral(" *") : part.title, box);
        title->setWordWrap(true);
        title->setStyleSheet(QStringLiteral("font-weight: 600;"));
        if (part.required)
            title->setToolTip(tr("Has to be answered"));
        layout->addWidget(title);
    }
    switch (part.kind) {
    case Kind::Image:
        if (part.tools && !m_canvasPlace)
            m_canvasPlace = box;
        if (!m_image) {
            m_image = new ImagePane(box);
            layout->addWidget(m_image, 1);
        }
        break;
    case Kind::SecondImage:
        if (!m_second) {
            m_second = new ImagePane(box);
            layout->addWidget(m_second, 1);
        }
        break;
    case Kind::Video:
        if (!m_clip) {
            m_clip = new ClipPlayer(box);
            layout->addWidget(m_clip, 1);
        }
        break;
    case Kind::Sound:
        if (!m_sound) {
            m_sound = new SoundStrip(box);
            layout->addWidget(m_sound);
            layout->addStretch();
        }
        break;
    case Kind::Choice: {
        QVector<QAbstractButton *> buttons;
        auto *group = part.several ? nullptr : new QButtonGroup(box);
        for (int i = 0; i < part.options.size(); ++i) {
            const QString text = i < 9 ? QStringLiteral("%1  %2").arg(i + 1).arg(part.options.at(i)) : part.options.at(i);
            QAbstractButton *button = part.several ? static_cast<QAbstractButton *>(new QCheckBox(text, box)) : new QRadioButton(text, box);
            button->setFocusPolicy(Qt::TabFocus);
            layout->addWidget(button);
            if (group)
                group->addButton(button, i);
            connect(button, &QAbstractButton::toggled, this, &ScreenView::note);
            buttons.append(button);
        }
        layout->addStretch();
        built.read = [buttons, part]() -> QVariant {
            QStringList chosen;
            for (int i = 0; i < buttons.size(); ++i) {
                if (buttons.at(i)->isChecked())
                    chosen << part.options.at(i);
            }
            if (chosen.isEmpty())
                return QVariant();
            return part.several ? QVariant(chosen) : QVariant(chosen.first());
        };
        built.write = [buttons, group, part](const QVariant &value) {
            const QStringList chosen = value.toStringList();
            if (group)
                group->setExclusive(false);
            for (int i = 0; i < buttons.size(); ++i)
                buttons.at(i)->setChecked(chosen.contains(part.options.at(i)));
            if (group)
                group->setExclusive(true);
        };
        built.digit = [buttons](int digit) {
            if (digit < 1 || digit > buttons.size())
                return false;
            buttons.at(digit - 1)->click();
            return true;
        };
        break;
    }
    case Kind::Rating: {
        auto *row = new QHBoxLayout;
        row->setSpacing(1);
        const int stars = std::clamp(int(part.most), 2, 10);
        auto value = std::make_shared<int>(0);
        QVector<QToolButton *> buttons;
        for (int i = 0; i < stars; ++i) {
            auto *star = new QToolButton(box);
            star->setAutoRaise(true);
            star->setStyleSheet(QStringLiteral("font-size: 16pt; color: #f0b95a;"));
            star->setFocusPolicy(Qt::TabFocus);
            row->addWidget(star);
            buttons.append(star);
        }
        row->addStretch();
        layout->addLayout(row);
        layout->addStretch();
        const auto show = [buttons, value] {
            for (int i = 0; i < buttons.size(); ++i)
                buttons.at(i)->setText(i < *value ? QStringLiteral("\u2605") : QStringLiteral("\u2606"));
        };
        show();
        for (int i = 0; i < stars; ++i) {
            connect(buttons.at(i), &QToolButton::clicked, this, [this, value, show, i] {
                *value = *value == i + 1 ? 0 : i + 1;      // once more takes it back
                show();
                note();
            });
        }
        built.read = [value] { return *value > 0 ? QVariant(*value) : QVariant(); };
        built.write = [value, show, stars](const QVariant &given) {
            *value = std::clamp(given.toInt(), 0, stars);
            show();
        };
        built.digit = [buttons, stars](int digit) {
            if (digit < 1 || digit > stars)
                return false;
            buttons.at(digit - 1)->click();
            return true;
        };
        break;
    }
    case Kind::Number: {
        // One step below the least stands for "no answer".
        auto *spin = new QDoubleSpinBox(box);
        const bool whole = std::floor(part.least) == part.least && std::floor(part.most) == part.most;
        spin->setDecimals(whole ? 0 : 3);
        const double step = whole ? 1.0 : 0.1;
        spin->setSingleStep(step);
        spin->setRange(part.least - step, part.most);
        spin->setSpecialValueText(tr("no answer"));
        spin->setValue(spin->minimum());
        layout->addWidget(spin);
        layout->addStretch();
        connect(spin, &QDoubleSpinBox::valueChanged, this, &ScreenView::note);
        built.read = [spin] { return spin->value() > spin->minimum() ? QVariant(spin->value()) : QVariant(); };
        built.write = [spin](const QVariant &value) { spin->setValue(value.isValid() ? value.toDouble() : spin->minimum()); };
        break;
    }
    case Kind::Date: {
        auto *date = new QDateEdit(box);
        date->setCalendarPopup(true);
        date->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
        date->setMinimumDate(QDate(1799, 12, 31));
        date->setSpecialValueText(tr("no answer"));
        date->setDate(date->minimumDate());
        layout->addWidget(date);
        layout->addStretch();
        connect(date, &QDateEdit::dateChanged, this, &ScreenView::note);
        built.read = [date] { return date->date() > date->minimumDate() ? QVariant(date->date().toString(Qt::ISODate)) : QVariant(); };
        built.write = [date](const QVariant &value) {
            const QDate given = QDate::fromString(value.toString(), Qt::ISODate);
            date->setDate(given.isValid() ? given : date->minimumDate());
        };
        break;
    }
    case Kind::Text:
        if (part.lines <= 1) {
            auto *line = new QLineEdit(box);
            layout->addWidget(line);
            layout->addStretch();
            connect(line, &QLineEdit::textChanged, this, &ScreenView::note);
            built.read = [line] { return line->text().trimmed().isEmpty() ? QVariant() : QVariant(line->text().trimmed()); };
            built.write = [line](const QVariant &value) { line->setText(value.toString()); };
        } else {
            auto *text = new QPlainTextEdit(box);
            text->setTabChangesFocus(true);
            text->setMinimumHeight(text->fontMetrics().lineSpacing() * std::min(part.lines, 6) + 12);
            layout->addWidget(text, 1);
            connect(text, &QPlainTextEdit::textChanged, this, &ScreenView::note);
            built.read = [text] { return text->toPlainText().trimmed().isEmpty() ? QVariant() : QVariant(text->toPlainText().trimmed()); };
            built.write = [text](const QVariant &value) { text->setPlainText(value.toString()); };
        }
        break;
    case Kind::Ranking: {
        auto *list = new QListWidget(box);
        list->setDragDropMode(QAbstractItemView::InternalMove);
        list->setToolTip(tr("Drag into the right order, the first one on top"));
        list->addItems(part.options);
        layout->addWidget(list, 1);
        // An order that nobody has touched is no answer.
        auto touched = std::make_shared<bool>(false);
        connect(list->model(), &QAbstractItemModel::rowsMoved, this, [this, touched] {
            *touched = true;
            note();
        });
        built.read = [list, touched]() -> QVariant {
            if (!*touched)
                return QVariant();
            QStringList order;
            for (int i = 0; i < list->count(); ++i)
                order << list->item(i)->text();
            return order;
        };
        built.write = [list, touched, part](const QVariant &value) {
            QStringList order = value.toStringList();
            *touched = !order.isEmpty();
            order.removeIf([&part](const QString &one) { return !part.options.contains(one); });
            for (const QString &one : part.options) {
                if (!order.contains(one))
                    order << one;
            }
            list->clear();
            list->addItems(order);
        };
        break;
    }
    case Kind::Answers: {
        m_answersPlace = new QWidget(box);
        new QVBoxLayout(m_answersPlace);
        m_answersPlace->setStyleSheet(QStringLiteral("QPushButton:checked { background: #12A594; border-color: #12A594; color: white; font-weight: 600; }"));
        m_answersPlace->layout()->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(m_answersPlace, 1);
        built.read = [this] { return m_better.isEmpty() ? QVariant() : QVariant(m_better); };
        built.write = [this](const QVariant &value) {
            m_better = value.toString();
            for (QPushButton *button : m_answersPlace->findChildren<QPushButton *>())
                button->setChecked(button->property("answer").toString() == m_better);
        };
        built.digit = [this](int digit) {
            for (QPushButton *button : m_answersPlace->findChildren<QPushButton *>()) {
                if (button->property("digit").toInt() == digit) {
                    button->click();
                    return true;
                }
            }
            return false;
        };
        break;
    }
    case Kind::Heading: {
        auto *text = new QLabel(part.title, box);
        text->setWordWrap(true);
        text->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 14pt;"));
        layout->addWidget(text);
        layout->addStretch();
        break;
    }
    case Kind::Note: {
        auto *text = new QLabel(part.title, box);
        text->setWordWrap(true);
        text->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        text->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(text, 1);
        break;
    }
    }
    return built;
}

void ScreenView::showComparison(const Comparison *comparison)
{
    m_better.clear();
    if (!m_answersPlace)
        return;
    QLayout *old = m_answersPlace->layout();
    while (QLayoutItem *item = old->takeAt(0)) {
        if (QWidget *widget = item->widget())
            delete widget;
        delete item;
    }
    auto *layout = static_cast<QVBoxLayout *>(old);
    if (!comparison) {
        layout->addWidget(new QLabel(tr("There is no question with several answers here."), m_answersPlace));
        return;
    }
    auto *prompt = new QLabel(comparison->prompt, m_answersPlace);
    prompt->setWordWrap(true);
    prompt->setTextInteractionFlags(Qt::TextSelectableByMouse);
    prompt->setStyleSheet(QStringLiteral("font-size: 12pt;"));
    layout->addWidget(prompt);
    auto *area = new QScrollArea(m_answersPlace);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    auto *inside = new QWidget(area);
    auto *cards = new QVBoxLayout(inside);
    cards->setContentsMargins(0, 0, 0, 0);
    // In an order of its own for each question, the same every time: who always sees the same
    // model first tends to choose it. And without names, for the same reason.
    QVector<int> order(comparison->answers.size());
    std::iota(order.begin(), order.end(), 0);
    std::mt19937 random(uint(qHash(comparison->id, 1)));
    std::shuffle(order.begin(), order.end(), random);
    const auto button = [this](const QString &text, const QString &answer, int digit) {
        auto *one = new QPushButton(text, m_answersPlace);
        one->setCheckable(true);
        one->setAutoDefault(false);
        one->setFocusPolicy(Qt::TabFocus);
        one->setProperty("answer", answer);
        one->setProperty("digit", digit);
        connect(one, &QPushButton::clicked, this, [this, one] {
            const bool on = one->isChecked();
            m_better = on ? one->property("answer").toString() : QString();
            for (QPushButton *other : m_answersPlace->findChildren<QPushButton *>())
                other->setChecked(other == one && on);
            note();
        });
        return one;
    };
    for (int place = 0; place < order.size(); ++place) {
        auto *frame = new QFrame(inside);
        frame->setFrameShape(QFrame::StyledPanel);
        auto *row = new QHBoxLayout(frame);
        row->addWidget(button(tr("%1  This one").arg(place + 1), QString::number(order.at(place) + 1), place + 1), 0, Qt::AlignTop);
        auto *text = new QLabel(comparison->answers.at(order.at(place)).text, frame);
        text->setWordWrap(true);
        text->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        text->setTextInteractionFlags(Qt::TextSelectableByMouse);
        row->addWidget(text, 1);
        cards->addWidget(frame);
    }
    cards->addStretch();
    area->setWidget(inside);
    layout->addWidget(area, 1);
    auto *neither = new QWidget(m_answersPlace);
    auto *row = new QHBoxLayout(neither);
    row->setContentsMargins(0, 0, 0, 0);
    row->addWidget(button(tr("Equally good"), QStringLiteral("equal"), 0));
    row->addWidget(button(tr("All of them bad"), QStringLiteral("all_bad"), 0));
    row->addStretch();
    layout->addWidget(neither);
}

void ScreenView::setItem(const Item &item)
{
    m_quiet = true;
    if (m_image) {
        if (item.image.isNull())
            m_image->setMessage(item.imageNote.isEmpty() ? tr("There is no image here.") : item.imageNote);
        else
            m_image->setImage(item.image, item.imageNote);
        m_image->setShapes(item.shapes, item.colors);
    }
    if (m_second) {
        if (item.second.isNull())
            m_second->setMessage(item.secondNote.isEmpty() ? tr("There is no second image.") : item.secondNote);
        else
            m_second->setImage(item.second, item.secondNote);
        m_second->setShapes(item.secondShapes, item.colors);
    }
    if (m_clip)
        m_clip->setClip(item.from, item.to, item.rate, item.frameAt);
    if (m_sound)
        m_sound->setSound(item.sound, item.soundFrom, item.soundTo);
    showComparison(item.comparison);
    for (const Built &one : std::as_const(m_parts)) {
        if (one.write)
            one.write(QVariant());
    }
    m_quiet = false;
    updateShown();
}

QVariantMap ScreenView::answers() const
{
    QVariantMap all;
    for (const Built &one : m_parts) {
        if (one.read) {
            if (const QVariant value = one.read(); value.isValid())
                all.insert(one.part.name, value);
        }
    }
    // Hidden ones say nothing, and that may hide others.
    for (int round = 0; round < m_parts.size(); ++round) {
        const qsizetype before = all.size();
        for (const Built &one : m_parts) {
            if (one.read && all.contains(one.part.name) && !Screen::shown(one.part, all))
                all.remove(one.part.name);
        }
        if (all.size() == before)
            break;
    }
    return all;
}

void ScreenView::setAnswers(const QVariantMap &answers)
{
    m_quiet = true;
    for (const Built &one : std::as_const(m_parts)) {
        if (one.write)
            one.write(answers.value(one.part.name));
    }
    m_quiet = false;
    updateShown();
}

void ScreenView::updateShown()
{
    const QVariantMap now = answers();
    for (const Built &one : std::as_const(m_parts))
        one.box->setVisible(Screen::shown(one.part, now));
}

bool ScreenView::pressDigit(int digit)
{
    const QVariantMap now = answers();
    const Built *last = nullptr;
    for (const Built &one : std::as_const(m_parts)) {
        if (!one.digit || !Screen::shown(one.part, now))
            continue;
        last = &one;
        if (!now.contains(one.part.name) || one.part.several)
            return one.digit(digit);
    }
    // All are answered: another choice in the last one.
    return last && last->digit(digit);
}

bool ScreenView::wantsCanvas() const
{
    return m_canvasPlace != nullptr;
}

void ScreenView::setCanvas(QWidget *canvas)
{
    if (!m_canvasPlace || !canvas)
        return;
    m_canvas = canvas;
    m_image->hide();
    static_cast<QVBoxLayout *>(m_canvasPlace->layout())->addWidget(canvas, 1);
    canvas->show();
}

QWidget *ScreenView::takeCanvas()
{
    QWidget *canvas = m_canvas;
    if (canvas) {
        m_canvasPlace->layout()->removeWidget(canvas);
        canvas->setParent(nullptr);
        m_image->show();
    }
    m_canvas = nullptr;
    return canvas;
}
