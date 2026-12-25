#include "screendesigner.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

// ---- the grid -----------------------------------------------------------------------------------

DesignCanvas::DesignCanvas(Screen *screen, QWidget *parent)
    : QWidget(parent)
    , m_screen(screen)
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

int DesignCanvas::rows() const
{
    // Always room for one more below.
    return std::max(14, m_screen->rows() + 2);
}

QSizeF DesignCanvas::cell() const
{
    return {double(width()) / Screen::kColumns, double(height()) / rows()};
}

QRectF DesignCanvas::place(const QRect &cells) const
{
    const QSizeF one = cell();
    return QRectF(cells.x() * one.width(), cells.y() * one.height(), cells.width() * one.width(), cells.height() * one.height()).adjusted(3, 3, -3, -3);
}

int DesignCanvas::partAt(const QPointF &at) const
{
    if (m_selected >= 0 && m_selected < m_screen->parts.size() && place(m_screen->parts.at(m_selected).cells).contains(at))
        return m_selected;
    for (int i = int(m_screen->parts.size()) - 1; i >= 0; --i) {
        if (place(m_screen->parts.at(i).cells).contains(at))
            return i;
    }
    return -1;
}

void DesignCanvas::select(int index)
{
    m_selected = index;
    m_moving = m_sizing = false;        // the mouse may still hold a part that is gone now
    update();
    emit selectionChanged(index);
}

void DesignCanvas::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(rect(), palette().color(QPalette::Base));
    const QSizeF one = cell();
    painter.setPen(QPen(palette().color(QPalette::Mid), 1, Qt::DotLine));
    for (int column = 1; column < Screen::kColumns; ++column)
        painter.drawLine(QPointF(column * one.width(), 0), QPointF(column * one.width(), height()));
    for (int row = 1; row < rows(); ++row)
        painter.drawLine(QPointF(0, row * one.height()), QPointF(width(), row * one.height()));
    for (int i = 0; i < m_screen->parts.size(); ++i) {
        const ScreenPart &part = m_screen->parts.at(i);
        const QRectF box = place(part.cells);
        const bool chosen = i == m_selected;
        QColor fill = part.asks() ? QColor(18, 165, 148, 70) : QColor(110, 130, 160, 60);
        painter.setBrush(fill);
        painter.setPen(QPen(chosen ? QColor(18, 165, 148) : palette().color(QPalette::Mid), chosen ? 2.5 : 1.0));
        painter.drawRoundedRect(box, 5, 5);
        painter.setPen(palette().color(QPalette::Text));
        QFont bold = font();
        bold.setBold(true);
        painter.setFont(bold);
        const QRectF text = box.adjusted(7, 5, -7, -5);
        painter.drawText(text, Qt::AlignTop | Qt::AlignLeft, painter.fontMetrics().elidedText(ScreenPart::kindName(part.kind) + (part.required ? QStringLiteral(" *") : QString()), Qt::ElideRight, int(text.width())));
        painter.setFont(font());
        QString about = part.title;
        if (!part.options.isEmpty())
            about += (about.isEmpty() ? QString() : QStringLiteral("\n")) + part.options.join(QStringLiteral(" / "));
        if (!part.onlyWhen.isEmpty())
            about += QStringLiteral("\n") + tr("only when %1").arg(part.onlyWhen);
        painter.drawText(text.adjusted(0, painter.fontMetrics().height() + 2, 0, 0), Qt::AlignTop | Qt::AlignLeft | Qt::TextWordWrap, about);
        if (chosen) {
            painter.setBrush(QColor(18, 165, 148));
            painter.setPen(Qt::NoPen);
            painter.drawRect(QRectF(box.right() - 9, box.bottom() - 9, 9, 9));
        }
    }
    if (m_screen->parts.isEmpty())
        painter.drawText(rect(), Qt::AlignCenter, tr("Add parts with the buttons on the left, then drag them where they belong."));
}

void DesignCanvas::mousePressEvent(QMouseEvent *event)
{
    setFocus();
    const int index = partAt(event->position());
    select(index);
    if (index < 0)
        return;
    const QRectF box = place(m_screen->parts.at(index).cells);
    m_sizing = QRectF(box.right() - 14, box.bottom() - 14, 18, 18).contains(event->position());
    m_moving = !m_sizing;
    m_grab = event->position();
    m_before = m_screen->parts.at(index).cells;
}

void DesignCanvas::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_moving && !m_sizing) {
        const int index = partAt(event->position());
        const QRectF box = index < 0 ? QRectF() : place(m_screen->parts.at(index).cells);
        setCursor(index < 0 ? Qt::ArrowCursor : QRectF(box.right() - 14, box.bottom() - 14, 18, 18).contains(event->position()) && index == m_selected ? Qt::SizeFDiagCursor : Qt::SizeAllCursor);
        return;
    }
    const QSizeF one = cell();
    const QPointF by = event->position() - m_grab;
    const int dx = int(std::lround(by.x() / one.width())), dy = int(std::lround(by.y() / one.height()));
    QRect cells = m_before;
    if (m_sizing)
        cells.setSize(QSize(std::clamp(m_before.width() + dx, 1, Screen::kColumns - m_before.x()), std::clamp(m_before.height() + dy, 1, 40)));
    else
        cells.moveTo(std::clamp(m_before.x() + dx, 0, Screen::kColumns - m_before.width()), std::clamp(m_before.y() + dy, 0, 60));
    if (cells != m_screen->parts.at(m_selected).cells) {
        m_screen->parts[m_selected].cells = cells;
        update();
        emit changed();
    }
}

void DesignCanvas::mouseReleaseEvent(QMouseEvent *)
{
    m_moving = m_sizing = false;
}

void DesignCanvas::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Delete && m_selected >= 0)
        emit deleteRequested();
    else
        QWidget::keyPressEvent(event);
}

// ---- the window ------------------------------------------------------------------------------------

ScreenDesigner::ScreenDesigner(const Screen &screen, QWidget *parent)
    : QDialog(parent)
    , m_screen(screen)
    , m_canvas(new DesignCanvas(&m_screen, this))
    , m_name(new QLineEdit(screen.name, this))
    , m_unit(new QComboBox(this))
    , m_seconds(new QDoubleSpinBox(this))
    , m_properties(new QWidget(this))
    , m_form(new QFormLayout)
    , m_kind(new QLabel(this))
    , m_title(new QPlainTextEdit(this))
    , m_partName(new QLineEdit(this))
    , m_options(new QPlainTextEdit(this))
    , m_several(new QCheckBox(tr("More than one can be ticked"), this))
    , m_imageClass(new QCheckBox(tr("Also a class of the image"), this))
    , m_required(new QCheckBox(tr("Has to be answered"), this))
    , m_tools(new QCheckBox(tr("With all drawing tools"), this))
    , m_least(new QDoubleSpinBox(this))
    , m_most(new QDoubleSpinBox(this))
    , m_lines(new QSpinBox(this))
    , m_onlyWhen(new QLineEdit(this))
    , m_problems(new QLabel(this))
    , m_ok(nullptr)
{
    setWindowTitle(tr("Design a Screen"));
    setObjectName(QStringLiteral("screenDesigner"));
    for (const ScreenPart &part : screen.parts)
        m_namesBefore << part.name;
    m_name->setObjectName(QStringLiteral("designName"));
    m_partName->setObjectName(QStringLiteral("designPartName"));
    m_title->setObjectName(QStringLiteral("designTitle"));
    m_options->setObjectName(QStringLiteral("designOptions"));
    m_unit->addItem(tr("every image"), int(Screen::Unit::Images));
    m_unit->addItem(tr("a video in pieces"), int(Screen::Unit::Stretches));
    m_unit->addItem(tr("questions with several answers"), int(Screen::Unit::Comparisons));
    m_unit->setCurrentIndex(m_unit->findData(int(screen.unit)));
    m_seconds->setRange(0.2, 3600);
    m_seconds->setSuffix(tr(" s"));
    m_seconds->setValue(screen.seconds);
    m_title->setMaximumHeight(70);
    m_title->setTabChangesFocus(true);
    m_options->setMaximumHeight(110);
    m_options->setTabChangesFocus(true);
    m_options->setToolTip(tr("One on each line. The keys 1 to 9 choose them."));
    m_least->setRange(-1e9, 1e9);
    m_most->setRange(-1e9, 1e9);
    m_lines->setRange(1, 40);
    m_onlyWhen->setPlaceholderText(tr("usable = no"));
    m_onlyWhen->setToolTip(tr("Shown only when another question has this answer: its name, =, and the answer"));
    m_partName->setToolTip(tr("What the answer is called in exports"));
    m_problems->setWordWrap(true);
    m_problems->setStyleSheet(QStringLiteral("color: #f0b95a;"));

    auto *left = new QVBoxLayout;
    left->addWidget(new QLabel(tr("Add:"), this));
    using Kind = ScreenPart::Kind;
    for (const Kind kind : {Kind::Image, Kind::SecondImage, Kind::Video, Kind::Sound, Kind::Choice, Kind::Rating, Kind::Number, Kind::Date, Kind::Text, Kind::Ranking, Kind::Answers, Kind::Heading, Kind::Note}) {
        auto *button = new QPushButton(ScreenPart::kindName(kind), this);
        button->setObjectName(QStringLiteral("add_") + ScreenPart::kindIds().at(int(kind)));
        button->setAutoDefault(false);
        connect(button, &QPushButton::clicked, this, [this, kind] { add(kind); });
        left->addWidget(button);
        if (kind == Kind::Sound || kind == Kind::Answers)
            left->addSpacing(8);
    }
    left->addStretch();

    m_form->addRow(m_kind);
    m_form->addRow(tr("Question or text:"), m_title);
    m_form->addRow(tr("Name of the answer:"), m_partName);
    m_form->addRow(tr("Options:"), m_options);
    m_form->addRow(QString(), m_several);
    m_form->addRow(QString(), m_imageClass);
    m_form->addRow(QString(), m_tools);
    m_form->addRow(tr("Least:"), m_least);
    m_form->addRow(tr("Most:"), m_most);
    m_form->addRow(tr("Lines:"), m_lines);
    m_form->addRow(QString(), m_required);
    m_form->addRow(tr("Only when:"), m_onlyWhen);
    auto *remove = new QPushButton(tr("Delete This Part"), this);
    remove->setAutoDefault(false);
    m_form->addRow(remove);
    auto *rows = new QVBoxLayout(m_properties);
    rows->addLayout(m_form);
    rows->addStretch();
    auto *scroll = new QScrollArea(this);
    scroll->setWidget(m_properties);
    scroll->setWidgetResizable(true);
    scroll->setMinimumWidth(320);

    auto *top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("Name:"), this));
    top->addWidget(m_name, 1);
    top->addWidget(new QLabel(tr("Goes through:"), this));
    top->addWidget(m_unit);
    top->addWidget(m_seconds);
    auto *middle = new QHBoxLayout;
    middle->addLayout(left);
    middle->addWidget(m_canvas, 1);
    middle->addWidget(scroll);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    m_ok = buttons->button(QDialogButtonBox::Save);
    m_ok->setObjectName(QStringLiteral("designSave"));
    m_ok->setAutoDefault(false);
    auto *tryIt = buttons->addButton(tr("Try It"), QDialogButtonBox::ActionRole);
    tryIt->setAutoDefault(false);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addLayout(middle, 1);
    layout->addWidget(m_problems);
    layout->addWidget(buttons);
    resize(1180, 720);

    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(tryIt, &QPushButton::clicked, this, [this] { emit tryRequested(m_screen); });
    connect(m_name, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_screen.name = text.simplified();
        updateProblems();
    });
    connect(m_unit, &QComboBox::currentIndexChanged, this, [this] {
        m_screen.unit = Screen::Unit(m_unit->currentData().toInt());
        updateProblems();
    });
    connect(m_seconds, &QDoubleSpinBox::valueChanged, this, [this](double value) { m_screen.seconds = value; });
    connect(m_canvas, &DesignCanvas::selectionChanged, this, &ScreenDesigner::showPart);
    connect(m_canvas, &DesignCanvas::changed, this, &ScreenDesigner::updateProblems);
    const auto removePart = [this] {
        const int index = m_canvas->selected();
        if (index < 0 || index >= m_screen.parts.size())
            return;
        m_screen.parts.removeAt(index);
        m_namesBefore.removeAt(index);
        m_canvas->select(-1);
        updateProblems();
    };
    connect(m_canvas, &DesignCanvas::deleteRequested, this, removePart);
    connect(remove, &QPushButton::clicked, this, removePart);
    connect(m_title, &QPlainTextEdit::textChanged, this, &ScreenDesigner::takePart);
    connect(m_options, &QPlainTextEdit::textChanged, this, &ScreenDesigner::takePart);
    connect(m_partName, &QLineEdit::textChanged, this, &ScreenDesigner::takePart);
    connect(m_onlyWhen, &QLineEdit::textChanged, this, &ScreenDesigner::takePart);
    for (QCheckBox *box : {m_several, m_imageClass, m_required, m_tools})
        connect(box, &QCheckBox::toggled, this, &ScreenDesigner::takePart);
    for (QDoubleSpinBox *box : {m_least, m_most})
        connect(box, &QDoubleSpinBox::valueChanged, this, &ScreenDesigner::takePart);
    connect(m_lines, &QSpinBox::valueChanged, this, &ScreenDesigner::takePart);
    showPart();
    updateProblems();
}

void ScreenDesigner::add(ScreenPart::Kind kind)
{
    using Kind = ScreenPart::Kind;
    ScreenPart part;
    part.kind = kind;
    QSize size(4, 2);
    switch (kind) {
    case Kind::Image:
        size = QSize(8, 10);
        part.tools = std::none_of(m_screen.parts.cbegin(), m_screen.parts.cend(), [](const ScreenPart &one) { return one.kind == Kind::Image; });
        break;
    case Kind::SecondImage:
        size = QSize(6, 10);
        break;
    case Kind::Video:
        size = QSize(8, 10);
        break;
    case Kind::Sound:
        size = QSize(8, 1);
        break;
    case Kind::Choice:
        part.title = tr("What is it?");
        part.options = QStringList{tr("yes"), tr("no")};
        size = QSize(4, 3);
        break;
    case Kind::Rating:
        part.title = tr("How good is it?");
        break;
    case Kind::Number:
        part.title = tr("How many?");
        part.most = 100;
        break;
    case Kind::Date:
        part.title = tr("When?");
        break;
    case Kind::Text:
        part.title = tr("Remarks");
        part.lines = 3;
        size = QSize(4, 3);
        break;
    case Kind::Ranking:
        part.title = tr("In which order?");
        part.options = QStringList{tr("first"), tr("second"), tr("third")};
        size = QSize(4, 4);
        break;
    case Kind::Answers:
        part.title = tr("Which answer is the better one?");
        part.required = true;
        size = QSize(8, 8);
        m_unit->setCurrentIndex(m_unit->findData(int(Screen::Unit::Comparisons)));
        break;
    case Kind::Heading:
        part.title = tr("Heading");
        size = QSize(12, 1);
        break;
    case Kind::Note:
        part.title = tr("What to look for, and what counts as what.");
        break;
    }
    if (part.asks())
        part.name = m_screen.freeName(part.title);
    part.cells = m_screen.freePlace(size);
    m_screen.parts.append(part);
    m_namesBefore << QString();
    m_canvas->select(int(m_screen.parts.size()) - 1);
    m_canvas->setFocus();
    updateProblems();
}

QMap<QString, QString> ScreenDesigner::renamed() const
{
    QMap<QString, QString> names;
    for (int i = 0; i < m_screen.parts.size(); ++i) {
        if (const QString before = m_namesBefore.value(i); !before.isEmpty() && before != m_screen.parts.at(i).name)
            names.insert(before, m_screen.parts.at(i).name);
    }
    return names;
}

void ScreenDesigner::showPart()
{
    using Kind = ScreenPart::Kind;
    const int index = m_canvas->selected();
    m_properties->setEnabled(index >= 0);
    const ScreenPart part = index >= 0 ? m_screen.parts.at(index) : ScreenPart();
    m_filling = true;
    m_kind->setText(index >= 0 ? QStringLiteral("<b>%1</b>").arg(ScreenPart::kindName(part.kind)) : tr("Choose a part on the grid."));
    m_title->setPlainText(part.title);
    m_partName->setText(part.name);
    m_options->setPlainText(part.options.join(QLatin1Char('\n')));
    m_several->setChecked(part.several);
    m_imageClass->setChecked(part.imageClass);
    m_required->setChecked(part.required);
    m_tools->setChecked(part.tools);
    m_least->setValue(part.least);
    m_most->setValue(part.most);
    m_lines->setValue(part.lines);
    m_onlyWhen->setText(part.onlyWhen);
    const auto row = [this, index](QWidget *widget, bool wanted) { m_form->setRowVisible(widget, index >= 0 && wanted); };
    const bool options = part.kind == Kind::Choice || part.kind == Kind::Ranking;
    row(m_title, part.asks() || part.kind == Kind::Heading || part.kind == Kind::Note);
    row(m_partName, part.asks());
    row(m_options, options);
    row(m_several, part.kind == Kind::Choice);
    row(m_imageClass, part.kind == Kind::Choice);
    row(m_required, part.asks());
    row(m_tools, part.kind == Kind::Image);
    row(m_least, part.kind == Kind::Number);
    row(m_most, part.kind == Kind::Number || part.kind == Kind::Rating);
    row(m_lines, part.kind == Kind::Text);
    m_filling = false;
}

void ScreenDesigner::takePart()
{
    const int index = m_canvas->selected();
    if (m_filling || index < 0)
        return;
    ScreenPart &part = m_screen.parts[index];
    part.title = m_title->toPlainText().trimmed();
    part.name = m_partName->text().simplified();
    part.options.clear();
    for (const QString &line : m_options->toPlainText().split(QLatin1Char('\n'))) {
        if (!line.simplified().isEmpty() && !part.options.contains(line.simplified()))
            part.options << line.simplified();
    }
    part.several = m_several->isChecked();
    part.imageClass = m_imageClass->isChecked();
    part.required = m_required->isChecked();
    part.tools = m_tools->isChecked();
    part.least = m_least->value();
    part.most = m_most->value();
    part.lines = m_lines->value();
    part.onlyWhen = m_onlyWhen->text().trimmed();
    m_canvas->update();
    updateProblems();
}

void ScreenDesigner::updateProblems()
{
    m_seconds->setVisible(m_screen.unit == Screen::Unit::Stretches);
    QStringList problems = m_screen.problems();
    if (m_screen.name.isEmpty())
        problems.prepend(tr("Give the screen a name."));
    m_problems->setText(problems.mid(0, 4).join(QLatin1Char('\n')));
    m_ok->setEnabled(problems.isEmpty());
}
