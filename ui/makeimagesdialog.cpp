#include "makeimagesdialog.h"

#include "recentpaths.h"

#include "../core/project.h"
#include "placechooser.h"
#include "filechooser.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QVBoxLayout>
#include <algorithm>

namespace {

QPixmap thumbnail(const ImageMaker::Made &one)
{
    const QSize room(220, 165);
    QImage small = one.image.scaled(room, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    QPainter painter(&small);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(double(small.width()) / one.image.width(), double(small.height()) / one.image.height());
    QPen pen(QColor(18, 165, 148), 2);
    pen.setCosmetic(true);
    painter.setPen(pen);
    for (const AnnoShape &shape : one.labels.shapes()) {
        const QVector<QPointF> ring = shape.outline();
        if (ring.size() >= 3)
            painter.drawPolygon(QPolygonF(ring));
    }
    return QPixmap::fromImage(small);
}

} // namespace

MakeImagesDialog::MakeImagesDialog(const Project &project, QWidget *parent)
    : QDialog(parent)
    , m_project(project)
    , m_maker(new ImageMaker(this))
    , m_url(new QLineEdit(this))
    , m_kind(new QComboBox(this))
    , m_where(new QComboBox(this))
    , m_prompts(new QPlainTextEdit(this))
    , m_negative(new QLineEdit(this))
    , m_each(new QSpinBox(this))
    , m_strength(new QDoubleSpinBox(this))
    , m_steps(new QSpinBox(this))
    , m_guidance(new QDoubleSpinBox(this))
    , m_list(new QListWidget(this))
    , m_note(new QLabel(this))
    , m_bar(new QProgressBar(this))
    , m_run(new QPushButton(this))
    , m_save(new QPushButton(tr("Keep the Ticked Ones..."), this))
{
    setWindowTitle(tr("New Training Images"));
    setObjectName(QStringLiteral("makeImagesDialog"));
    m_url->setObjectName(QStringLiteral("makeUrl"));
    m_prompts->setObjectName(QStringLiteral("makePrompts"));
    m_run->setObjectName(QStringLiteral("makeRun"));
    m_save->setObjectName(QStringLiteral("makeSave"));
    m_list->setObjectName(QStringLiteral("makeList"));
    auto *intro = new QLabel(tr("An image model on your computer or network makes images of rare cases: fog, snow, night. With new surroundings your labelled "
                                "objects stay as they are, pixel for pixel, and so do their labels. Look at each one: the model may paint an object of your "
                                "classes into the background, which then has no label. They are only used for training, never to measure a model."), this);
    intro->setWordWrap(true);
    QSettings settings;
    offerComputers(m_url, 1234, QString());
    m_url->setText(settings.value(QStringLiteral("ai/imageServer"), QStringLiteral("http://localhost:1234")).toString());
    m_url->setToolTip(tr("sd-server of stable-diffusion.cpp: http://localhost:1234. AUTOMATIC1111 or Forge with --api: http://localhost:7860"));
    m_kind->addItem(tr("New surroundings for labelled objects"), true);
    m_kind->addItem(tr("Whole images from words, without labels"), false);
    m_where->addItem(tr("this image"), 0);
    m_where->addItem(tr("all images with labels"), 1);
    m_prompts->setPlaceholderText(tr("One description on each line, in English:\na street at night in heavy rain, photograph\na snowy country road, photograph"));
    m_prompts->setMaximumHeight(110);
    QStringList names;
    for (const LabelClass &label : m_project.labelSchema().classes())
        names << label.trainingName();
    m_negative->setText(names.join(QStringLiteral(", ")));
    m_negative->setToolTip(tr("Your classes stand here so that no further ones are painted into the background"));
    m_each->setRange(1, 50);
    m_strength->setRange(0.1, 1.0);
    m_strength->setSingleStep(0.05);
    m_strength->setValue(0.9);
    m_strength->setToolTip(tr("1: entirely new surroundings. Less keeps more of what is there."));
    m_steps->setRange(1, 200);
    m_steps->setValue(20);
    m_steps->setToolTip(tr("More takes longer. Quick models (Turbo, Lightning, schnell) want 1 to 8."));
    m_guidance->setRange(0.0, 30.0);
    m_guidance->setSingleStep(0.5);
    m_guidance->setValue(7.0);
    m_guidance->setToolTip(tr("How closely the description is followed. Quick models and FLUX want 1."));
    m_list->setViewMode(QListView::IconMode);
    m_list->setIconSize(QSize(220, 165));
    m_list->setResizeMode(QListView::Adjust);
    m_list->setMovement(QListView::Static);
    m_list->setSpacing(6);
    m_note->setWordWrap(true);
    m_bar->hide();

    auto *numbers = new QHBoxLayout;
    for (const auto &[text, box] : {std::pair<QString, QWidget *>(tr("Each"), m_each), std::pair<QString, QWidget *>(tr("Change"), m_strength), std::pair<QString, QWidget *>(tr("Steps"), m_steps),
                                    std::pair<QString, QWidget *>(tr("Guidance"), m_guidance)}) {
        numbers->addWidget(new QLabel(text, this));
        numbers->addWidget(box);
    }
    numbers->addStretch();
    auto *form = new QFormLayout;
    form->addRow(tr("Image server:"), m_url);
    form->addRow(tr("Make:"), m_kind);
    form->addRow(tr("From:"), m_where);
    form->addRow(tr("Show:"), m_prompts);
    form->addRow(tr("But not:"), m_negative);
    form->addRow(tr("How:"), numbers);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    buttons->addButton(m_run, QDialogButtonBox::ActionRole);
    buttons->addButton(m_save, QDialogButtonBox::ActionRole);
    m_run->setAutoDefault(false);
    m_save->setAutoDefault(false);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addLayout(form);
    layout->addWidget(m_list, 1);
    layout->addWidget(m_note);
    layout->addWidget(m_bar);
    layout->addWidget(buttons);
    resize(800, 760);

    connect(buttons, &QDialogButtonBox::rejected, this, &MakeImagesDialog::reject);
    connect(m_run, &QPushButton::clicked, this, &MakeImagesDialog::startOrStop);
    connect(m_save, &QPushButton::clicked, this, &MakeImagesDialog::save);
    connect(m_kind, &QComboBox::currentIndexChanged, this, &MakeImagesDialog::updateState);
    connect(m_where, &QComboBox::currentIndexChanged, this, &MakeImagesDialog::updateState);
    connect(m_prompts, &QPlainTextEdit::textChanged, this, &MakeImagesDialog::updateState);
    connect(m_each, &QSpinBox::valueChanged, this, &MakeImagesDialog::updateState);
    connect(m_list, &QListWidget::itemChanged, this, &MakeImagesDialog::updateState);
    connect(m_maker, &ImageMaker::made, this, &MakeImagesDialog::add);
    connect(m_maker, &ImageMaker::progress, this, [this](int done, int total) {
        m_bar->setMaximum(total);
        m_bar->setValue(done);
        m_note->setText(done == 0 ? tr("The first one takes longer, while the model is loaded.") : tr("%1 of %2 made.").arg(done).arg(total));
    });
    connect(m_maker, &ImageMaker::finished, this, [this](const QString &error) {
        m_bar->hide();
        m_note->setText(!error.isEmpty() ? QStringLiteral("<span style='color:#f0b95a'>%1</span>").arg(error.toHtmlEscaped())
                                         : tr("Untick those with mistakes: new objects of your classes, or an object that no longer fits its surroundings."));
        updateState();
    });
    updateState();
}

ImageMaker::Setup MakeImagesDialog::setup() const
{
    ImageMaker::Setup setup;
    setup.url = m_url->text().trimmed();
    setup.surroundings = m_kind->currentData().toBool();
    for (const QString &line : m_prompts->toPlainText().split(QLatin1Char('\n'))) {
        if (!line.simplified().isEmpty())
            setup.prompts << line.simplified();
    }
    setup.negative = m_negative->text().trimmed();
    setup.each = m_each->value();
    setup.strength = m_strength->value();
    setup.steps = m_steps->value();
    setup.guidance = m_guidance->value();
    // Others than those that were made already.
    setup.seed = m_nextSeed;
    return setup;
}

QList<int> MakeImagesDialog::frames() const
{
    QList<int> frames;
    if (m_where->currentData().toInt() == 0) {
        if (m_project.currentIndex() >= 0)
            frames << m_project.currentIndex();
        return frames;
    }
    for (int frame = 0; frame < m_project.frameCount(); ++frame) {
        if (!m_project.annotationsAt(frame).isLeftOut() && !m_project.resolvedShapes(frame).isEmpty())
            frames << frame;
    }
    return frames;
}

void MakeImagesDialog::startOrStop()
{
    if (m_maker->isRunning()) {
        m_maker->stop();
        return;
    }
    QSettings().setValue(QStringLiteral("ai/imageServer"), m_url->text().trimmed());
    QString error;
    if (!m_maker->start(m_project, frames(), setup(), &error)) {
        m_note->setText(QStringLiteral("<span style='color:#f0b95a'>%1</span>").arg(error.toHtmlEscaped()));
        return;
    }
    m_bar->show();
    updateState();
}

void MakeImagesDialog::add(const ImageMaker::Made &one)
{
    m_made.append(one);
    m_nextSeed = std::max(m_nextSeed, one.seed + 1);
    auto *item = new QListWidgetItem(QIcon(thumbnail(one)), one.prompt.left(40), m_list);
    item->setToolTip(one.prompt);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
    item->setCheckState(Qt::Checked);
}

QVector<ImageMaker::Made> MakeImagesDialog::kept() const
{
    QVector<ImageMaker::Made> kept;
    for (int row = 0; row < m_list->count(); ++row) {
        if (m_list->item(row)->checkState() == Qt::Checked)
            kept.append(m_made.at(row));
    }
    return kept;
}

void MakeImagesDialog::save()
{
    const QString chosen = FileChooser::getExistingDirectory(this, tr("Folder for the New Images"), RecentPaths::dir(RecentPaths::Datasets));
    if (chosen.isEmpty())
        return;
    QString folder = chosen;
    for (int number = 1; !QDir(folder).isEmpty(); ++number)
        folder = QStringLiteral("%1/ai-made-%2").arg(chosen).arg(number);
    QString error;
    if (!ImageMaker::save(m_project, kept(), setup(), folder, &error)) {
        QMessageBox::warning(this, windowTitle(), error);
        return;
    }
    RecentPaths::remember(RecentPaths::Datasets, folder);
    m_made.clear();
    m_list->clear();
    m_note->setText(tr("They are in %1, with a project of their own. Dataset > Merge Datasets puts them together with yours.").arg(QDir::toNativeSeparators(folder)));
    updateState();
}

void MakeImagesDialog::updateState()
{
    const bool running = m_maker->isRunning();
    const bool surroundings = m_kind->currentData().toBool();
    m_where->setEnabled(surroundings);
    m_strength->setEnabled(surroundings);
    const int count = int(setup().prompts.size()) * m_each->value() * (surroundings ? int(frames().size()) : 1);
    m_run->setText(running ? tr("Stop") : count > 0 ? tr("Make %1").arg(count) : tr("Make"));
    m_run->setEnabled(running || count > 0);
    m_save->setEnabled(!running && !kept().isEmpty());
}

void MakeImagesDialog::reject()
{
    if (!m_made.isEmpty()
        && QMessageBox::question(this, windowTitle(), tr("%n new image(s) are not kept yet. Close all the same?", nullptr, int(m_made.size()))) != QMessageBox::Yes)
        return;
    m_maker->stop();
    m_made.clear();
    QDialog::reject();
}
