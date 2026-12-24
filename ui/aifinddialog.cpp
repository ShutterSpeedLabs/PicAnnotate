#include "aifinddialog.h"

#include "serverchooser.h"

#include "../core/project.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QVBoxLayout>

AiFindDialog::AiFindDialog(const Project &project, QWidget *parent)
    : QDialog(parent)
    , m_project(project)
    , m_boxes(new QRadioButton(tr("Boxes around objects"), this))
    , m_classes(new QRadioButton(tr("Classes of whole images"), this))
    , m_words(new QPlainTextEdit(this))
    , m_about(new QLineEdit(this))
    , m_where(new QComboBox(this))
    , m_chooser(new ServerChooser(this))
    , m_warning(new QLabel(this))
    , m_note(new QLabel(this))
    , m_run(new QPushButton(tr("Find"), this))
{
    setWindowTitle(tr("Boxes and Classes by an AI Model"));
    setObjectName(QStringLiteral("aiFindDialog"));
    m_words->setObjectName(QStringLiteral("aiFindWords"));
    m_run->setObjectName(QStringLiteral("aiFindRun"));
    auto *intro = new QLabel(tr("A vision-language model looks for what you name. Boxes come as predictions that you accept or reject. For many images a "
                                "detector of your own is quicker and mostly more exact; this is for a start, and for things that are hard to name."), this);
    intro->setWordWrap(true);
    m_boxes->setChecked(true);
    m_words->setTabChangesFocus(true);
    m_words->setMaximumHeight(100);
    m_words->setToolTip(tr("One on each line. The classes of the project stand there at first."));
    m_about->setPlaceholderText(tr("For example: thermal images from a car, driving in a city"));
    m_where->addItem(tr("This image"), int(ThisImage));
    m_where->addItem(tr("Images without labels"), int(Unlabelled));
    m_where->addItem(tr("All images"), int(AllImages));
    m_warning->setWordWrap(true);
    m_warning->setStyleSheet(QStringLiteral("color: #f0b95a;"));
    m_note->setWordWrap(true);
    m_about->setText(QSettings().value(QStringLiteral("drafts/about")).toString());

    auto *kinds = new QHBoxLayout;
    kinds->addWidget(m_boxes);
    kinds->addWidget(m_classes);
    kinds->addStretch();
    auto *form = new QFormLayout;
    form->addRow(tr("Find:"), kinds);
    form->addRow(tr("Of these:"), m_words);
    form->addRow(tr("About the images:"), m_about);
    form->addRow(tr("Where:"), m_where);
    form->addRow(tr("AI model:"), m_chooser);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    buttons->addButton(m_run, QDialogButtonBox::ActionRole);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addLayout(form);
    layout->addWidget(m_warning);
    layout->addWidget(m_note);
    layout->addStretch();
    layout->addWidget(buttons);
    resize(620, 440);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_run, &QPushButton::clicked, this, [this] {
        QSettings().setValue(QStringLiteral("drafts/about"), m_about->text());
        if (ServerChooser::confirm(this, {{setup().server, m_chooser->model(), int(frames().size())}}))
            emit runRequested();
    });
    connect(m_boxes, &QRadioButton::toggled, this, [this] {
        m_edited = false;
        refresh();
    });
    connect(m_words, &QPlainTextEdit::textChanged, this, [this] {
        m_edited = true;
        updateState();
    });
    connect(m_chooser, &ServerChooser::changed, this, &AiFindDialog::updateState);
    connect(m_where, &QComboBox::currentIndexChanged, this, &AiFindDialog::updateState);
    m_chooser->setSettings(ChatServer::Settings::saved());
    refresh();
}

void AiFindDialog::refresh()
{
    if (!m_edited) {
        QStringList names;
        const LabelSchema &schema = m_boxes->isChecked() ? m_project.labelSchema() : m_project.imageClasses().schema;
        for (const LabelClass &label : schema.classes())
            names << label.trainingName();
        const QSignalBlocker blocker(m_words);
        m_words->setPlainText(names.join(QLatin1Char('\n')));
    }
    updateState();
}

VlmFindRun::Setup AiFindDialog::setup() const
{
    VlmFindRun::Setup setup;
    setup.server = m_chooser->settings();
    setup.boxes = m_boxes->isChecked();
    setup.onlyOne = m_project.imageClasses().onlyOne;
    setup.about = m_about->text().trimmed();
    for (const QString &line : m_words->toPlainText().split(QLatin1Char('\n'))) {
        const QString name = line.simplified();
        if (!name.isEmpty() && !setup.classes.contains(name))
            setup.classes << name;
    }
    return setup;
}

QList<int> AiFindDialog::frames() const
{
    if (m_where->currentData().toInt() == ThisImage)
        return m_project.currentIndex() >= 0 ? QList<int>{m_project.currentIndex()} : QList<int>();
    QList<int> frames;
    for (int frame = 0; frame < m_project.frameCount(); ++frame) {
        const FrameAnnotations &one = m_project.annotationsAt(frame);
        const bool labelled = m_boxes->isChecked() ? !m_project.resolvedShapes(frame).isEmpty() || one.boxesComplete() : !one.imageClasses().isEmpty();
        if (!one.isLeftOut() && (!labelled || m_where->currentData().toInt() == AllImages))
            frames << frame;
    }
    return frames;
}

void AiFindDialog::setNote(const QString &text)
{
    m_note->setText(text);
}

void AiFindDialog::updateState()
{
    const QString warning = m_boxes->isChecked() ? VlmFinder::warningFor(m_chooser->settings().model) : QString();
    m_warning->setText(warning);
    m_warning->setVisible(!warning.isEmpty());
    const int count = int(frames().size());
    m_run->setText(count == 1 ? tr("Find") : tr("Find on %1 Images").arg(count));
    m_run->setEnabled(m_project.hasSource() && count > 0 && !setup().classes.isEmpty() && m_chooser->isReady());
}

void AiFindDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    refresh();
}
