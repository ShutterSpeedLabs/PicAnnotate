#include "detectortrainwindow.h"

#include "charts.h"
#include "losschart.h"
#include "progressrunner.h"
#include "recentpaths.h"
#include "theme.h"

#include "../ai/modelmanager.h"
#include "../remote/remotedisk.h"
#include "../core/project.h"
#include "trainingplace.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using DetectorDataset::Task;

namespace {

const QString kGroup = QStringLiteral("training/detector/");

QString howLong(double seconds)
{
    if (seconds < 90)
        return QObject::tr("%n second(s)", nullptr, int(seconds));
    if (seconds < 5400)
        return QObject::tr("%n minute(s)", nullptr, int(std::lround(seconds / 60)));
    return QObject::tr("%1 hours").arg(seconds / 3600.0, 0, 'f', 1);
}

QString percent(double value)
{
    return value < 0.0 ? QStringLiteral("–") : QString::number(100.0 * value, 'f', 1);
}

QString taskText(const QString &task)
{
    if (task == QLatin1String("outlines"))
        return QObject::tr("outlines");
    if (task == QLatin1String("turned"))
        return QObject::tr("turned boxes");
    if (task == QLatin1String("keypoints"))
        return QObject::tr("keypoints");
    if (task == QLatin1String("classes"))
        return QObject::tr("classes of images");
    return QObject::tr("boxes");
}

QJsonObject readJson(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

} // namespace

DetectorTrainWindow::DetectorTrainWindow(const Project &project, const Host &host, QWidget *parent)
    : QDialog(parent)
    , m_project(project)
    , m_host(host)
    , m_run(new TrainRun(this))
    , m_task(new QComboBox(this))
    , m_supply(new QLabel(this))
    , m_name(new QLineEdit(this))
    , m_model(new QComboBox(this))
    , m_modelNote(new QLabel(this))
    , m_begin(new QComboBox(this))
    , m_epochs(new QDoubleSpinBox(this))
    , m_batch(new QSpinBox(this))
    , m_size(new QSpinBox(this))
    , m_rate(new QLineEdit(this))
    , m_quick(new QCheckBox(tr("Only a quick try:"), this))
    , m_quickSteps(new QSpinBox(this))
    , m_heldOut(new QSpinBox(this))
    , m_split(new QLabel(this))
    , m_checked(new QCheckBox(tr("Only images that were checked"), this))
    , m_link(new QCheckBox(tr("Link the images instead of copying them"), this))
    , m_folder(new QLineEdit(this))
    , m_python(new QLineEdit(this))
    , m_pythonState(new QLabel(this))
    , m_state(new QLabel(this))
    , m_progress(new QProgressBar(this))
    , m_loss(new LossChart(this))
    , m_curve(new CurveChart(this))
    , m_rounds(new QTableWidget(this))
    , m_log(new QPlainTextEdit(this))
    , m_start(new QPushButton(tr("Start"), this))
    , m_continue(new QPushButton(tr("Continue"), this))
    , m_stop(new QPushButton(tr("Stop"), this))
    , m_use(new QPushButton(tr("Use in PicAnnotate"), this))
    , m_score(new QPushButton(tr("Score It on My Labels..."), this))
    , m_unsure(new QPushButton(tr("What to Label Next..."), this))
{
    setWindowTitle(tr("Train a Detector"));
    setObjectName(QStringLiteral("detectorTrainWindow"));
    setWindowFlag(Qt::WindowMaximizeButtonHint);
    m_task->setObjectName(QStringLiteral("detectorTask"));
    m_name->setObjectName(QStringLiteral("detectorName"));
    m_model->setObjectName(QStringLiteral("detectorModel"));
    m_folder->setObjectName(QStringLiteral("detectorFolder"));
    m_python->setObjectName(QStringLiteral("detectorPython"));
    m_start->setObjectName(QStringLiteral("detectorStart"));
    m_continue->setObjectName(QStringLiteral("detectorContinue"));
    m_stop->setObjectName(QStringLiteral("detectorStop"));
    m_use->setObjectName(QStringLiteral("detectorUse"));
    m_score->setObjectName(QStringLiteral("detectorScore"));
    m_unsure->setObjectName(QStringLiteral("detectorUnsure"));
    m_rounds->setObjectName(QStringLiteral("detectorRounds"));
    for (QLabel *label : {m_supply, m_modelNote, m_split, m_pythonState}) {
        label->setWordWrap(true);
        label->setStyleSheet(QStringLiteral("color: gray;"));
    }
    m_state->setWordWrap(true);
    m_state->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_task->addItem(tr("Boxes around objects"), int(Task::Boxes));
    m_task->addItem(tr("Outlines of objects"), int(Task::Outlines));
    m_task->addItem(tr("Turned boxes"), int(Task::Turned));
    m_task->addItem(tr("Keypoints"), int(Task::Keypoints));
    m_task->addItem(tr("Classes of whole images"), int(Task::Classes));
    m_name->setPlaceholderText(tr("What the model will be called"));
    m_begin->setToolTip(tr("A model that knows your objects already needs fewer epochs. One that was trained on wrong labels keeps some of the wrong."));
    m_epochs->setRange(1, 1000);
    m_epochs->setDecimals(0);
    m_epochs->setToolTip(tr("How often every image is trained on. With a few hundred images 30 to 60 are usual, with many thousands 10 to 20."));
    m_batch->setRange(0, 256);
    m_batch->setSpecialValueText(tr("automatic"));
    m_batch->setToolTip(tr("How many images are on the card at once. Automatic finds what fits; lower it when the memory is not enough."));
    m_size->setRange(0, 2048);
    m_size->setSingleStep(32);
    m_size->setSpecialValueText(tr("the model's own"));
    m_size->setSuffix(tr(" px"));
    m_size->setToolTip(tr("Larger shows small objects better, and takes more memory and time"));
    m_rate->setMaximumWidth(90);
    m_quickSteps->setRange(5, 5000);
    m_quickSteps->setValue(30);
    m_quickSteps->setSuffix(tr(" steps"));
    m_quick->setToolTip(tr("Shows within minutes whether everything works, before a run of hours. The model is worth nothing then."));
    m_heldOut->setRange(5, 50);
    m_heldOut->setValue(15);
    m_heldOut->setSuffix(tr(" %"));
    m_link->setToolTip(tr("Saves the space of a second copy. The links are the same files as yours: do not edit the images in the training folder then."));
    m_python->setPlaceholderText(tr("The Python with RF-DETR in it"));

    auto *numbers = new QHBoxLayout;
    numbers->addWidget(m_epochs);
    numbers->addWidget(new QLabel(tr("At once:"), this));
    numbers->addWidget(m_batch);
    numbers->addWidget(new QLabel(tr("Learning rate:"), this));
    numbers->addWidget(m_rate);
    numbers->addStretch();
    auto *quick = new QHBoxLayout;
    quick->addWidget(m_quick);
    quick->addWidget(m_quickSteps);
    quick->addStretch();
    auto *held = new QHBoxLayout;
    held->addWidget(m_heldOut);
    held->addWidget(m_split, 1);
    auto *folderRow = new QHBoxLayout;
    auto *chooseFolder = new QPushButton(tr("Choose..."), this);
    folderRow->addWidget(m_folder, 1);
    folderRow->addWidget(chooseFolder);
    auto *pythonRow = new QHBoxLayout;
    auto *choosePython = new QPushButton(tr("Choose..."), this);
    pythonRow->addWidget(m_python, 1);
    pythonRow->addWidget(choosePython);
    auto *makePython = new QPushButton(this);
    pythonRow->addWidget(makePython);
    m_place = new TrainingPlace(m_python, choosePython, makePython, m_pythonState, true, this);
    connect(m_place, &TrainingPlace::changed, this, &DetectorTrainWindow::examinePython);

    auto *setup = new QGroupBox(tr("What to train"), this);
    auto *form = new QFormLayout(setup);
    form->addRow(tr("It learns:"), m_task);
    form->addRow(QString(), m_supply);
    form->addRow(tr("Name:"), m_name);
    form->addRow(tr("Size of the model:"), m_model);
    form->addRow(QString(), m_modelNote);
    form->addRow(tr("Begin with:"), m_begin);
    form->addRow(tr("Epochs:"), numbers);
    form->addRow(tr("Image size:"), m_size);
    form->addRow(tr("Held out:"), held);
    form->addRow(QString(), m_checked);
    form->addRow(QString(), quick);
    form->addRow(tr("Folder:"), folderRow);
    form->addRow(QString(), m_link);
    form->addRow(tr("Python:"), pythonRow);
    form->addRow(QString(), m_pythonState);

    m_rounds->setColumnCount(7);
    m_rounds->setHorizontalHeaderLabels({tr("Round"), tr("When"), tr("Learnt"), tr("Images"), tr("Objects"), tr("Score"), tr("AP50")});
    m_rounds->verticalHeader()->hide();
    m_rounds->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_rounds->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_rounds->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_rounds->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_rounds->setMinimumHeight(110);
    m_rounds->setToolTip(tr("Every round of this project. When the score hardly rises any more, more labels of the same kind do not help."));
    m_log->setReadOnly(true);
    m_log->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_log->setMinimumHeight(60);
    m_log->setPlaceholderText(tr("What the script says"));
    auto *charts = new QHBoxLayout;
    charts->addWidget(m_loss, 1);
    charts->addWidget(m_curve, 1);
    auto *how = new QGroupBox(tr("How it goes"), this);
    auto *howLayout = new QVBoxLayout(how);
    howLayout->addWidget(m_state);
    howLayout->addWidget(m_progress);
    howLayout->addLayout(charts, 3);
    howLayout->addWidget(m_rounds, 2);
    howLayout->addWidget(m_log, 1);

    m_stop->setToolTip(tr("Ends after the step it is at and saves, so that Continue can go on from there"));
    m_continue->setToolTip(tr("Goes on from where it was stopped"));
    m_use->setToolTip(tr("Takes the trained model into the Model Manager and chooses it for finding objects"));
    m_score->setToolTip(tr("Opens Dataset > Scores: every mistake with its image"));
    m_unsure->setToolTip(tr("The images without labels that the model is least sure of teach it the most"));
    auto *close = new QPushButton(tr("Close"), this);
    close->setToolTip(tr("The training goes on"));
    auto *buttons = new QHBoxLayout;
    for (QPushButton *button : {m_start, m_continue, m_stop, m_use, m_score, m_unsure})
        buttons->addWidget(button);
    buttons->addStretch();
    buttons->addWidget(close);
    for (QPushButton *button : {m_start, m_continue, m_stop, m_use, m_score, m_unsure, close, chooseFolder, choosePython})
        button->setAutoDefault(false);

    auto *columns = new QHBoxLayout;
    columns->addWidget(setup, 5);
    columns->addWidget(how, 6);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(columns, 1);
    layout->addLayout(buttons);
    resize(1160, 700);

    connect(m_task, &QComboBox::currentIndexChanged, this, &DetectorTrainWindow::showTask);
    connect(m_model, &QComboBox::currentIndexChanged, this, [this] { m_modelNote->setText(m_model->currentData(Qt::UserRole + 1).toString()); });
    connect(m_quick, &QCheckBox::toggled, this, &DetectorTrainWindow::updateButtons);
    connect(m_folder, &QLineEdit::editingFinished, this, [this] {
        if (!m_run->isActive())
            m_run->attach(output());
        showRun();
    });
    connect(chooseFolder, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getExistingDirectory(this, tr("Folder for the Training"), QFileInfo(folder()).absolutePath());
        if (path.isEmpty())
            return;
        // A folder with other things in it gets one of its own inside.
        const QDir chosen(path);
        const bool free = chosen.isEmpty() || QFileInfo::exists(chosen.filePath(QStringLiteral("task.json")));
        m_folder->setText(QDir::toNativeSeparators(free ? path : chosen.filePath(QStringLiteral("detector"))));
        if (!m_run->isActive())
            m_run->attach(output());
        showRun();
    });
    connect(m_python, &QLineEdit::editingFinished, this, &DetectorTrainWindow::examinePython);
    connect(choosePython, &QPushButton::clicked, this, [this] { m_place->choose(this); });
    connect(m_start, &QPushButton::clicked, this, [this] { start(false); });
    connect(m_continue, &QPushButton::clicked, this, [this] { start(true); });
    connect(m_stop, &QPushButton::clicked, this, [this] {
        if (m_run->state() == TrainRun::State::Stopping
            && QMessageBox::question(this, tr("Stop Now"), tr("End it at once? What was learnt since the last checkpoint is lost.")) == QMessageBox::Yes)
            m_run->kill();
        else if (m_run->state() != TrainRun::State::Stopping)
            m_run->askToStop();
    });
    connect(m_use, &QPushButton::clicked, this, &DetectorTrainWindow::useModel);
    connect(m_score, &QPushButton::clicked, this, [this] {
        if (task() == Task::Classes)
            emit classifyRequested();
        else
            emit scoreRequested();
    });
    connect(m_unsure, &QPushButton::clicked, this, &DetectorTrainWindow::unsureRequested);
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    connect(m_run, &TrainRun::changed, this, [this] {
        noteRound();
        showRun();
    });

    QSettings settings;
    m_epochs->setValue(settings.value(kGroup + QStringLiteral("epochs"), 30).toDouble());
    m_batch->setValue(settings.value(kGroup + QStringLiteral("batch"), 0).toInt());
    m_link->setChecked(settings.value(kGroup + QStringLiteral("link"), false).toBool());
    projectOpened();
    examinePython();
    Theme::applyWindowChrome(this);
}

Task DetectorTrainWindow::task() const
{
    return Task(m_task->currentData().toInt());
}

QString DetectorTrainWindow::folder() const
{
    return QDir::cleanPath(QDir::fromNativeSeparators(m_folder->text().trimmed()));
}

QString DetectorTrainWindow::output() const
{
    return folder() + QStringLiteral("/trained");
}

void DetectorTrainWindow::projectOpened()
{
    // The task with the most to learn from, unless one was chosen for this project before.
    const QString last = m_project.notes().rounds.isEmpty() ? QString() : m_project.notes().rounds.last().task;
    int best = 0, most = -1;
    for (int i = 0; i < m_task->count(); ++i) {
        const Task one = Task(m_task->itemData(i).toInt());
        const DetectorDataset::Supply supply = DetectorDataset::supplyFor(m_project, one);
        m_task->setItemData(i, supply.images, Qt::UserRole + 1);
        m_task->setItemData(i, supply.objects, Qt::UserRole + 2);
        // Every outline has a box too, so boxes win only when there is nothing better.
        const int worth = supply.images * (one == Task::Boxes ? 1 : one == Task::Turned ? 0 : 2);
        if (worth > most) {
            most = worth;
            best = i;
        }
        if (DetectorDataset::nameOf(one) == last)
            best = i;
        if (DetectorDataset::nameOf(one) == last)
            most = 1 << 30;
    }
    m_task->setCurrentIndex(best);
    showTask();
}

void DetectorTrainWindow::showTask()
{
    const Task now = task();
    const int images = m_task->currentData(Qt::UserRole + 1).toInt(), objects = m_task->currentData(Qt::UserRole + 2).toInt();
    m_supply->setText(images == 0 ? now == Task::Classes ? tr("No image has a class yet.") : tr("Nothing of this kind is labelled yet.")
                      : now == Task::Classes ? tr("%n image(s) have a class.", nullptr, images)
                                             : tr("%1 objects on %n image(s).", nullptr, images).arg(objects));
    QSettings settings;
    m_model->clear();
    const auto model = [this](const QString &id, const QString &name, const QString &note) {
        m_model->addItem(name, id);
        m_model->setItemData(m_model->count() - 1, note, Qt::UserRole + 1);
    };
    if (now == Task::Classes) {
        model(QStringLiteral("nano"), tr("Nano (MobileNet V3)"), tr("The quickest, and the best with fewer than a few hundred images."));
        model(QStringLiteral("small"), tr("Small (EfficientNet B0)"), tr("The usual choice; with few images it needs more epochs."));
        model(QStringLiteral("medium"), tr("Medium (ConvNeXt tiny)"), tr("Better with fine differences; wants a graphics card."));
        model(QStringLiteral("large"), tr("Large (ConvNeXt small)"), tr("The best of them, and the slowest."));
    } else if (now == Task::Keypoints) {
        model(QStringLiteral("preview"), tr("RF-DETR Keypoint"), tr("Its makers call it a preview: it works, and may still change."));
    } else {
        const bool outlines = now != Task::Boxes;
        model(QStringLiteral("nano"), tr("Nano"), outlines ? tr("The quickest.") : tr("The quickest: about 0.2 seconds an image on a processor."));
        model(QStringLiteral("small"), tr("Small"), tr("The usual choice; fits a card with 8 GB."));
        model(QStringLiteral("medium"), tr("Medium"), tr("Better with small objects; wants 12 GB."));
        model(QStringLiteral("large"), tr("Large"), tr("The best of them; wants 16 GB or more."));
    }
    const int before = m_model->findData(settings.value(kGroup + DetectorDataset::nameOf(now) + QStringLiteral("/model"), QStringLiteral("small")));
    m_model->setCurrentIndex(std::max(0, before));
    m_rate->setText(now == Task::Classes ? QStringLiteral("3e-4") : now == Task::Keypoints ? QStringLiteral("2e-5") : QStringLiteral("1e-4"));
    m_size->setValue(0);
    const QString source = QFileInfo(m_project.sourcePath()).completeBaseName();
    m_name->setText(tr("%1, %2").arg(source.isEmpty() ? tr("My detector") : source, taskText(DetectorDataset::nameOf(now))));
    if (!m_run->isActive()) {
        const QString base = RecentPaths::dir(RecentPaths::Trainings, RecentPaths::ownFolder(QStringLiteral("PicAnnotate training")));
        QString name = source.isEmpty() ? QStringLiteral("detector") : source;
        m_folder->setText(QDir::toNativeSeparators(base + QLatin1Char('/') + name + QLatin1Char('-') + DetectorDataset::nameOf(now)));
        // Where it was trained last time.
        for (const TrainingRound &round : m_project.notes().rounds) {
            if (round.task == DetectorDataset::nameOf(now) && QFileInfo::exists(round.folder))
                m_folder->setText(QDir::toNativeSeparators(round.folder));
        }
        m_run->attach(output());
    }
    const DatasetSplit split = m_project.datasetSplit();
    m_heldOut->setVisible(split.val <= 0.0);
    m_split->setText(split.val > 0.0 ? tr("as in this project: %1 images for validation, %2 for the test").arg(split.count(DatasetPart::Val)).arg(split.count(DatasetPart::Test))
                                     : tr("of the images, to measure it by"));
    judgePython();
    showRounds();
    showRun();
}

QString DetectorTrainWindow::earlier() const
{
    const QString file = task() == Task::Classes ? QStringLiteral("best.pt") : QStringLiteral("checkpoint_best_total.pth");
    const QString path = output() + QLatin1Char('/') + file;
    const QJsonObject about = readJson(output() + QStringLiteral("/model.json"));
    if (!QFileInfo::exists(path) || about.isEmpty() || about[QStringLiteral("task")].toString() != DetectorDataset::nameOf(task()))
        return QString();
    // It must know the same classes: another number of them is another network.
    QStringList then;
    for (const QJsonValue &one : about[QStringLiteral("classes")].toArray())
        then << one.toString();
    QStringList now;
    const LabelSchema &schema = task() == Task::Classes ? m_project.imageClasses().schema : m_project.labelSchema();
    for (const LabelClass &label : schema.classes()) {
        if (then.contains(label.name))
            now << label.name;
    }
    return now == then ? path : QString();
}

void DetectorTrainWindow::showRounds()
{
    const QVector<TrainingRound> &rounds = m_project.notes().rounds;
    m_rounds->setRowCount(int(rounds.size()));
    for (int row = 0; row < rounds.size(); ++row) {
        const TrainingRound &one = rounds.at(row);
        const QDateTime when = QDateTime::fromString(one.trained, Qt::ISODate);
        const QStringList cells{one.name, QLocale().toString(when, QLocale::ShortFormat), taskText(one.task), QString::number(one.images),
                                QString::number(one.objects), percent(one.score), percent(one.score50)};
        for (int column = 0; column < cells.size(); ++column) {
            auto *item = new QTableWidgetItem(cells.at(column));
            if (column >= 3)
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            if (column == 0)
                item->setToolTip(tr("RF-DETR or torchvision, size \"%1\", measured on %2 images").arg(one.base, one.measuredOn));
            m_rounds->setItem(row, column, item);
        }
    }
    m_rounds->scrollToBottom();
    const QString before = m_begin->currentData().toString();
    m_begin->clear();
    m_begin->addItem(tr("ready weights, trained on everyday things"));
    if (const QString path = earlier(); !path.isEmpty())
        m_begin->addItem(tr("my model of the round before"), path);
    m_begin->setCurrentIndex(std::max(0, m_begin->findData(before)));
    m_begin->setEnabled(m_begin->count() > 1);
}

void DetectorTrainWindow::judgePython()
{
    m_pythonGood = false;
    if (m_found.isEmpty())
        return;     // it is still being looked at
    // Classes of images are learnt without RF-DETR. ONNX is needed by all of them: without it
    // the model could not be written once the training is over.
    const QStringList notForClasses{QStringLiteral("rfdetr"), QStringLiteral("pytorch_lightning")};
    QStringList missing;
    for (const QJsonValue &one : m_found[QStringLiteral("missing")].toArray()) {
        if (task() != Task::Classes || !notForClasses.contains(one.toString()))
            missing << (one.toString() == QLatin1String("PIL") ? QStringLiteral("pillow") : one.toString());
    }
    const QString version = m_found[QStringLiteral("python")].toString();
    const QString gpu = m_found[QStringLiteral("gpu")].toString();
    m_hasCard = !gpu.isEmpty();
    QString text;
    if (m_place->isLacking(m_found[QStringLiteral("path")].toString(), m_found[QStringLiteral("system")].toString()) && !m_found.contains(QStringLiteral("error"))) {
        updateButtons();
        return;
    }
    if (m_found.contains(QStringLiteral("error"))) {
        text = m_found[QStringLiteral("error")].toString();
    } else if (!missing.isEmpty()) {
        text = tr("Python %1 has no %2. Press Choose to put it there, or install it: pip install \"rfdetr[train,onnx]\" onnxruntime").arg(version, missing.join(QStringLiteral(", ")));
    } else {
        m_pythonGood = true;
        TrainRun::rememberPython(m_place->python(), true);
        text = tr("Python %1, PyTorch %2, ").arg(version, m_found[QStringLiteral("torch")].toString())
               + (gpu.isEmpty() ? tr("no NVIDIA card: a training takes days on the processor; only a quick try makes sense.")
                                : tr("%1 with %2 GB.").arg(gpu).arg(m_found[QStringLiteral("gpu_gb")].toDouble()));
        if (m_found.contains(QStringLiteral("gpu_error")))
            text += QLatin1Char(' ') + TrainRun::explain(m_found[QStringLiteral("gpu_error")].toString());
    }
    m_pythonState->setText(text);
    updateButtons();
}

void DetectorTrainWindow::examinePython()
{
    const QString python = m_place->python();
    m_pythonGood = false;
    if (python.isEmpty()) {
        m_pythonState->setText(tr("None found. The workstation's setup script makes one. Or make one yourself: Python 3.11 or newer, then "
                                  "pip install \"rfdetr[train,onnx]\" onnxruntime."));
        updateButtons();
        return;
    }
    m_pythonState->setText(tr("Looking at it ..."));
    m_found = QJsonObject();
    TrainRun::examine(python, this, [this, python](const QJsonObject &found) {
        if (python != m_place->python())
            return;
        m_found = found;
        judgePython();
    }, {QStringLiteral("torch"), QStringLiteral("torchvision"), QStringLiteral("PIL"), QStringLiteral("onnx"), QStringLiteral("rfdetr"), QStringLiteral("pytorch_lightning")});
    updateButtons();
}

QStringList DetectorTrainWindow::arguments(bool goOn) const
{
    QStringList list{QStringLiteral("--model"), m_model->currentData().toString(), QStringLiteral("--epochs"), QString::number(m_epochs->value()),
                     QStringLiteral("--batch"), QString::number(m_batch->value()), QStringLiteral("--lr"), m_rate->text().trimmed()};
    if (m_size->value() > 0) {
        // Every size of the networks can be cut into their windows.
        const int unit = task() == Task::Boxes ? 32 : task() == Task::Classes ? 32 : 24;
        list << QStringLiteral("--resolution") << QString::number(std::max(4, qRound(double(m_size->value()) / unit)) * unit);
    }
    if (m_quick->isChecked())
        list << QStringLiteral("--steps") << QString::number(m_quickSteps->value());
    if (goOn)
        list << QStringLiteral("--resume");
    else if (const QString begin = m_begin->currentData().toString(); !begin.isEmpty())
        list << QStringLiteral("--start-from") << begin;
    return list;
}

void DetectorTrainWindow::start(bool goOn)
{
    bool number = false;
    const double rate = m_rate->text().toDouble(&number);
    if (!number || rate <= 0.0 || rate > 1.0) {
        QMessageBox::warning(this, windowTitle(), tr("The learning rate must be a number such as 1e-4."));
        return;
    }
    if (RemoteDisk::isRemote(folder())) {
        QMessageBox::warning(this, windowTitle(), tr("Choose a folder on this computer. The images are sent to the computer that trains from here, and the model comes back into it."));
        return;
    }
    if (m_folder->text().trimmed().isEmpty() || QDir(folder()) == QDir(m_project.sourcePath())) {
        QMessageBox::warning(this, windowTitle(), tr("Choose a folder of its own for the training; your images stay where they are."));
        return;
    }
    if (!goOn && TrainRun::canContinue(output()) && m_begin->currentData().toString().isEmpty()
        && QMessageBox::question(this, windowTitle(), tr("This folder holds a trained model already:\n%1\n\nBegin afresh? The new one takes its place. "
                                                         "What you took into PicAnnotate stays there.").arg(QDir::toNativeSeparators(output())))
               != QMessageBox::Yes)
        return;
    QSettings settings;
    settings.setValue(kGroup + QStringLiteral("epochs"), m_epochs->value());
    settings.setValue(kGroup + QStringLiteral("batch"), m_batch->value());
    settings.setValue(kGroup + QStringLiteral("link"), m_link->isChecked());
    settings.setValue(kGroup + DetectorDataset::nameOf(task()) + QStringLiteral("/model"), m_model->currentData());
    begin(goOn);
}

void DetectorTrainWindow::begin(bool goOn)
{
    const QStringList list = arguments(goOn);
    if (!goOn) {
        const std::shared_ptr<void> still = m_host.beforeWriting();
        // The one that is begun with lies in the folder that is written anew.
        DetectorDataset::Options options;
        options.task = task();
        options.name = m_name->text().simplified();
        options.val = m_heldOut->value() / 100.0;
        options.onlyChecked = m_checked->isChecked();
        options.link = m_link->isChecked();
        DetectorDataset::Result written;
        ProgressRunner::run(this, windowTitle(), tr("Writing image %1 of %2"), [&](const ProgressRunner::Progress &progress) {
            options.progress = progress;
            written = DetectorDataset::write(m_project, folder(), options);
        });
        if (!written.ok) {
            if (!written.error.isEmpty())
                QMessageBox::warning(this, windowTitle(), written.error);
            return;
        }
        RecentPaths::remember(RecentPaths::Trainings, QFileInfo(folder()).absolutePath());
        if (!written.split.isEmpty())
            m_host.keepSplit(written.split);
        QString said = tr("%1 images to train on, %2 for validation, %3 for the test.").arg(written.images[0]).arg(written.images[1]).arg(written.images[2]);
        if (!written.notes.isEmpty())
            said += QLatin1Char('\n') + written.notes.join(QLatin1Char('\n'));
        m_state->setText(said);
        // Those of the run before would be taken for this one's.
        for (const char *old : {"last.ckpt", "stopped.ckpt", "last.pt", "model.json", "model.onnx"})
            QFile::remove(output() + QLatin1Char('/') + QLatin1String(old));
    }
    TrainRun::Setup setup;
    setup.python = m_place->python();
    setup.detectors = true;
    setup.script = folder() + (task() == Task::Classes ? QStringLiteral("/train_classes.py") : QStringLiteral("/train_detector.py"));
    setup.output = output();
    setup.arguments = list;
    m_start->setEnabled(false);
    m_host.makeRoom([this, setup] {
        QString error;
        if (!m_run->start(setup, &error))
            QMessageBox::warning(this, windowTitle(), error);
        showRun();
    });
}

void DetectorTrainWindow::noteRound()
{
    if (m_run->state() != TrainRun::State::Done || m_run->progress().modelPath.isEmpty())
        return;
    const QJsonObject about = readJson(m_run->progress().modelPath);
    const QString trained = about[QStringLiteral("trained")].toString();
    if (trained.isEmpty() || QDir(m_run->output()) != QDir(output()))
        return;
    ProjectNotes notes = m_project.notes();
    if (std::any_of(notes.rounds.cbegin(), notes.rounds.cend(), [&trained](const TrainingRound &one) { return one.trained == trained; }))
        return;
    const QJsonObject learnt = readJson(folder() + QStringLiteral("/task.json"));
    const QJsonObject scores = about[QStringLiteral("scores")].toObject();
    TrainingRound round;
    round.trained = trained;
    round.name = about[QStringLiteral("name")].toString();
    round.task = about[QStringLiteral("task")].toString();
    round.base = about[QStringLiteral("base")].toString();
    round.images = learnt[QStringLiteral("images")][QStringLiteral("train")].toInt();
    round.objects = learnt[QStringLiteral("objects")].toInt();
    round.score = scores[QStringLiteral("ap")].toDouble(scores[QStringLiteral("accuracy")].toDouble(scores[QStringLiteral("f1")].toDouble(-1.0)));
    round.score50 = scores[QStringLiteral("ap50")].toDouble(-1.0);
    round.measuredOn = scores[QStringLiteral("split")].toString();
    round.folder = folder();
    notes.rounds.append(round);
    m_host.setNotes(notes);
    showRounds();
}

void DetectorTrainWindow::useModel()
{
    QString error;
    const QString about = output() + QStringLiteral("/model.json");
    const QString trained = readJson(about)[QStringLiteral("trained")].toString();
    ProjectNotes notes = m_project.notes();
    for (TrainingRound &round : notes.rounds) {
        if (round.trained == trained && ModelManager::instance().isUsable(round.modelId)) {
            ModelManager::instance().use(round.modelId);
            m_state->setText(tr("%1 is chosen now.").arg(round.name));
            updateButtons();
            return;
        }
    }
    const QString id = ModelManager::instance().addTrained(about, m_name->text().simplified(), &error);
    if (id.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), error);
        return;
    }
    for (TrainingRound &round : notes.rounds) {
        if (round.trained == trained)
            round.modelId = id;
    }
    m_host.setNotes(notes);
    m_state->setText(task() == Task::Classes ? tr("Taken in. AI > Classes of Images uses it.") : tr("Taken in. The Predictions panel, tracks, label mistakes and scores use it now."));
    updateButtons();
}

void DetectorTrainWindow::updateButtons()
{
    const bool active = m_run->isActive();
    const bool some = m_task->currentData(Qt::UserRole + 1).toInt() > 0;
    m_quickSteps->setEnabled(m_quick->isChecked());
    m_start->setEnabled(!active && m_pythonGood && some);
    m_start->setToolTip(!some ? tr("Label something of this kind first") : !m_pythonGood ? tr("Choose a Python that has RF-DETR") : QString());
    // One that was trained on another computer goes on there, with the Python of that.
    m_continue->setEnabled(!active && (m_pythonGood || !m_run->place().isEmpty()) && m_run->state() != TrainRun::State::Done && TrainRun::canContinue(output()));
    m_stop->setEnabled(active);
    m_stop->setText(m_run->state() == TrainRun::State::Stopping ? tr("Stop Now") : tr("Stop"));
    const bool trained = !active && QFileInfo::exists(output() + QStringLiteral("/model.json"));
    m_use->setEnabled(trained);
    bool taken = false;
    for (const TrainingRound &round : m_project.notes().rounds)
        taken = taken || (round.task == DetectorDataset::nameOf(task()) && !round.modelId.isEmpty() && ModelManager::instance().isUsable(round.modelId));
    m_score->setEnabled(taken);
    m_score->setText(task() == Task::Classes ? tr("Classify Images...") : tr("Score It on My Labels..."));
    m_unsure->setEnabled(taken && task() != Task::Classes);
    for (QWidget *widget : {static_cast<QWidget *>(m_task), static_cast<QWidget *>(m_folder), static_cast<QWidget *>(m_model)})
        widget->setEnabled(!active);
}

void DetectorTrainWindow::showRun()
{
    using State = TrainRun::State;
    const TrainRun::Progress &p = m_run->progress();
    QString where = p.gpu.isEmpty() ? tr("the processor") : p.gpu;
    if (!m_run->place().isEmpty())
        where = tr("%1 of %2").arg(where, m_run->place());
    QString text;
    int value = 0, most = 100;
    switch (m_run->state()) {
    case State::Nothing:
        text = tr("Nothing is being trained.");
        break;
    case State::Starting:
        text = p.model.isEmpty() ? tr("Starting. The first time, the ready weights are downloaded.") : tr("%1 on %2: getting ready.").arg(p.model, where);
        if (!m_run->latest().isEmpty())
            text += QLatin1Char('\n') + m_run->latest().right(160);
        most = 0;
        break;
    case State::Training:
    case State::Stopping:
        value = p.step;
        most = std::max(1, p.steps);
        text = tr("%1 on %2. Step %3 of %4").arg(p.model, where).arg(p.step).arg(p.steps);
        if (!p.loss.isEmpty())
            text += tr(", loss %1").arg(p.loss.last().y(), 0, 'f', 3);
        if (!p.measured.isEmpty())
            text += tr(", %1 %2 so far").arg(p.measure, percent(std::max_element(p.measured.cbegin(), p.measured.cend(), [](const QPointF &a, const QPointF &b) { return a.y() < b.y(); })->y()));
        if (m_run->secondsLeft() > 0)
            text += tr(", about %1 left").arg(howLong(m_run->secondsLeft()));
        if (p.gpuUsedGb > 0)
            text += tr(". Memory: %1 of %2 GB").arg(p.gpuUsedGb, 0, 'f', 1).arg(p.gpuTotalGb, 0, 'f', 0);
        text += QLatin1Char('.');
        if (m_run->state() == State::Stopping)
            text += tr("\nStopping: it saves what it has learnt.");
        break;
    case State::Scoring:
        most = 0;
        text = tr("Trained. Now it is measured on the images that were held out.");
        break;
    case State::Done: {
        value = most;
        const QJsonObject &scores = p.detectorScores;
        QStringList numbers;
        for (const auto &[key, name] : {std::pair("ap", tr("AP %1")), std::pair("ap50", tr("AP50 %1")), std::pair("accuracy", tr("%1 % of the images right")),
                                        std::pair("precision", tr("precision %1")), std::pair("recall", tr("recall %1"))}) {
            if (scores.contains(QLatin1String(key)))
                numbers << name.arg(percent(scores[QLatin1String(key)].toDouble()));
        }
        text = numbers.isEmpty() ? tr("Done, but it could not be measured; the log says why.")
                                 : tr("Done. On the %1 images: %2.").arg(scores[QStringLiteral("split")].toString(), numbers.join(QStringLiteral(", ")));
        text += QLatin1Char(' ') + tr("Use in PicAnnotate takes it in.");
        break;
    }
    case State::Stopped:
        text = TrainRun::canContinue(m_run->output()) ? tr("Stopped at step %1. Continue goes on from there.").arg(p.step) : tr("Stopped.");
        break;
    case State::Failed:
        text = m_run->error();
        break;
    }
    m_state->setStyleSheet(m_run->state() == State::Failed ? QStringLiteral("color: #f0b95a;") : QString());
    m_state->setText(text);
    m_progress->setVisible(m_run->isActive());
    m_progress->setRange(0, most);
    m_progress->setValue(value);
    m_loss->setLoss(p.loss, p.steps);
    QVector<double> measured;
    for (const QPointF &one : p.measured)
        measured.append(one.y());
    if (measured.size() == 1)
        measured.prepend(0.0);
    m_curve->setCurves(p.measure.isEmpty() ? tr("How good it is after each epoch") : tr("%1 after each epoch").arg(p.measure), tr("part of the training"), p.measure,
                       measured.isEmpty() ? QVector<CurveChart::Curve>() : QVector<CurveChart::Curve>{{m_name->text(), ChartColors::kind(0), measured, -1.0}});
    if (m_log->toPlainText() != m_run->log().trimmed()) {
        m_log->setPlainText(m_run->log().trimmed());
        m_log->verticalScrollBar()->setValue(m_log->verticalScrollBar()->maximum());
    }
    updateButtons();
}
