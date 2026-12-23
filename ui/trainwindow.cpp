#include "trainwindow.h"

#include "recentpaths.h"
#include "theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

// The loss over the steps so far: raw values pale, their running average on top.
class LossChart : public QWidget
{
public:
    explicit LossChart(QWidget *parent)
        : QWidget(parent)
    {
        setMinimumHeight(130);
        setToolTip(QObject::tr("How wrong the model still is on the samples it trains on. It should fall quickly at first and "
                               "then more slowly. When it hardly moves, more epochs do not help."));
    }

    void setLoss(const QVector<QPointF> &loss, int steps)
    {
        m_loss = loss;
        m_steps = steps;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), Theme::Color::base());
        const QFontMetrics metrics = p.fontMetrics();
        const QRectF area = QRectF(rect()).adjusted(metrics.horizontalAdvance(QStringLiteral("00.00")) + 12, 10, -12,
                                                    -metrics.height() - 8);
        p.setPen(Theme::Color::muted());
        if (m_loss.size() < 2) {
            p.drawText(rect(), Qt::AlignCenter, QObject::tr("The loss will be drawn here"));
            return;
        }
        double highest = 0.0;
        for (const QPointF &one : std::as_const(m_loss))
            highest = std::max(highest, one.y());
        highest = std::max(highest * 1.05, 1e-6);
        const double last = std::max<double>(m_steps, m_loss.last().x());
        const auto place = [&](const QPointF &one) {
            return QPointF(area.left() + one.x() / last * area.width(), area.bottom() - one.y() / highest * area.height());
        };
        for (int i = 0; i <= 2; ++i) {
            const double y = area.bottom() - i * area.height() / 2;
            p.setPen(Theme::Color::border());
            p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
            p.setPen(Theme::Color::muted());
            p.drawText(QRectF(0, y - metrics.height() / 2.0, area.left() - 6, metrics.height()), Qt::AlignRight,
                       QString::number(highest * i / 2, 'f', 2));
        }
        p.drawText(QRectF(area.left(), area.bottom() + 3, area.width(), metrics.height()), Qt::AlignLeft, QStringLiteral("0"));
        p.drawText(QRectF(area.left(), area.bottom() + 3, area.width(), metrics.height()), Qt::AlignRight,
                   QObject::tr("step %1").arg(int(last)));

        QPainterPath raw, smooth;
        double average = m_loss.first().y();
        for (int i = 0; i < m_loss.size(); ++i) {
            average = 0.85 * average + 0.15 * m_loss.at(i).y();
            const QPointF a = place(m_loss.at(i)), b = place(QPointF(m_loss.at(i).x(), average));
            if (i == 0) {
                raw.moveTo(a);
                smooth.moveTo(b);
            } else {
                raw.lineTo(a);
                smooth.lineTo(b);
            }
        }
        QColor pale = Theme::Color::accent();
        pale.setAlpha(90);
        p.setPen(QPen(pale, 1));
        p.drawPath(raw);
        p.setPen(QPen(Theme::Color::accent(), 2));
        p.drawPath(smooth);
    }

private:
    QVector<QPointF> m_loss;
    int m_steps = 0;
};

namespace {

const QString kGroup = QStringLiteral("training");

struct Base
{
    const char *name;
    const char *note;      // what to expect on a 32 GB card
    bool fourBit;          // only fits a 32 GB card that way
};

QVector<Base> basesOf(VlmModel model)
{
    switch (model) {
    case VlmModel::PaliGemma:
        return {{"google/paligemma2-3b-pt-448", "3 billion parameters, 448 px. The usual choice.", false},
                {"google/paligemma2-3b-pt-896", "Sees small objects and fine print better; about four times slower.", false},
                {"google/paligemma2-3b-pt-224", "Quick, for large objects and whole-image questions.", false},
                {"google/paligemma2-10b-pt-448", "10 billion parameters: better language, about three times slower.", false},
                {"google/paligemma2-10b-pt-896", "The best of the two, and slow. Take one sample at once.", false}};
    case VlmModel::Gemma4:
        return {{"google/gemma-4-E4B-it", "The usual choice; about 16 GB.", false},
                {"google/gemma-4-E2B-it", "Smaller and quicker.", false},
                {"google/gemma-4-12B-it", "Needs about 24 GB.", false},
                {"google/gemma-4-31B-it", "Only in 4-bit and one sample at once, if at all.", true}};
    case VlmModel::Qwen:
        return {{"Qwen/Qwen3-VL-4B-Instruct", "The usual choice.", false},
                {"Qwen/Qwen3-VL-2B-Instruct", "Smaller and quicker.", false},
                {"Qwen/Qwen3-VL-8B-Instruct", "Better, and fits a 32 GB card.", false},
                {"Qwen/Qwen3.5-4B", "Newer. Needs the package flash-linear-attention to be quick.", false},
                {"Qwen/Qwen3.5-9B", "Newer and better. Needs the package flash-linear-attention to be quick.", false},
                {"Qwen/Qwen3.8-27B", "Only in 4-bit and one sample at once.", true}};
    case VlmModel::InternVl:
        return {{"OpenGVLab/InternVL3_5-4B-HF", "The usual choice.", false},
                {"OpenGVLab/InternVL3_5-2B-HF", "Smaller and quicker.", false},
                {"OpenGVLab/InternVL3_5-8B-HF", "Better, and fits a 32 GB card.", false}};
    case VlmModel::Florence2:
        return {{"florence-community/Florence-2-base", "Small and quick; the whole model is trained.", false},
                {"florence-community/Florence-2-large", "Three times as large, still quick.", false}};
    }
    return {};
}

QString outputName(VlmModel model)
{
    switch (model) {
    case VlmModel::PaliGemma: return QStringLiteral("paligemma-lora");
    case VlmModel::Gemma4:    return QStringLiteral("gemma4-lora");
    case VlmModel::Qwen:      return QStringLiteral("qwen-lora");
    case VlmModel::InternVl:  return QStringLiteral("internvl-lora");
    case VlmModel::Florence2: return QStringLiteral("florence2-tuned");
    }
    return QStringLiteral("trained");
}

int linesIn(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    int lines = 0;
    while (!file.atEnd())
        lines += file.readLine().trimmed().isEmpty() ? 0 : 1;
    return lines;
}

QString durationText(double seconds)
{
    if (seconds < 90)
        return QObject::tr("%n second(s)", nullptr, int(seconds));
    if (seconds < 5400)
        return QObject::tr("%n minute(s)", nullptr, int(std::lround(seconds / 60)));
    return QObject::tr("%1 hours").arg(seconds / 3600.0, 0, 'f', 1);
}

} // namespace

TrainWindow::TrainWindow(const MakeRoom &makeRoom, QWidget *parent)
    : QDialog(parent)
    , m_makeRoom(makeRoom)
    , m_run(new TrainRun(this))
    , m_folder(new QLineEdit(this))
    , m_folderState(new QLabel(this))
    , m_base(new QComboBox(this))
    , m_baseNote(new QLabel(this))
    , m_imageSize(new QComboBox(this))
    , m_epochs(new QDoubleSpinBox(this))
    , m_batch(new QSpinBox(this))
    , m_accumulate(new QSpinBox(this))
    , m_rate(new QLineEdit(this))
    , m_small(new QCheckBox(tr("4-bit base model (QLoRA)"), this))
    , m_quickSteps(new QSpinBox(this))
    , m_quick(new QCheckBox(tr("Only a quick try:"), this))
    , m_scoreSamples(new QSpinBox(this))
    , m_scoreSplit(new QComboBox(this))
    , m_python(new QLineEdit(this))
    , m_pythonState(new QLabel(this))
    , m_state(new QLabel(this))
    , m_progress(new QProgressBar(this))
    , m_chart(new LossChart(this))
    , m_scores(new QTableWidget(this))
    , m_log(new QPlainTextEdit(this))
    , m_startButton(new QPushButton(tr("Start"), this))
    , m_continueButton(new QPushButton(tr("Continue"), this))
    , m_scoreButton(new QPushButton(tr("Score Again"), this))
    , m_stopButton(new QPushButton(tr("Stop"), this))
    , m_compareButton(new QPushButton(tr("Compare with the Labels..."), this))
{
    setWindowTitle(tr("Train a Model"));
    setWindowFlag(Qt::WindowMaximizeButtonHint);

    for (QLabel *label : {m_folderState, m_baseNote, m_pythonState}) {
        label->setWordWrap(true);
        label->setStyleSheet(QStringLiteral("color: gray;"));
    }
    m_state->setWordWrap(true);
    m_state->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto *choose = new QPushButton(tr("Choose..."), this);
    auto *write = new QPushButton(tr("Export One..."), this);
    write->setToolTip(tr("Write a dataset for a vision-language model from the open project"));
    m_folder->setPlaceholderText(tr("A folder that PicAnnotate exported for a vision-language model"));
    auto *folderRow = new QHBoxLayout;
    folderRow->addWidget(m_folder, 1);
    folderRow->addWidget(choose);
    folderRow->addWidget(write);

    m_base->setEditable(true);
    m_base->setInsertPolicy(QComboBox::NoInsert);
    m_base->setToolTip(tr("A model on Hugging Face, or a folder with one. It is downloaded the first time."));
    m_imageSize->setToolTip(tr("How large the model gets each image. More shows small objects better, and takes more memory "
                               "and time. File > Check Dataset says how many objects are too small at each size."));
    m_epochs->setRange(0.1, 200);
    m_epochs->setDecimals(1);
    m_epochs->setToolTip(tr("How often every sample is trained on. 3 suits captions and questions; boxes usually need 10 or "
                            "more."));
    m_batch->setRange(1, 64);
    m_batch->setToolTip(tr("How many samples are on the card at once. Lower it when the memory is not enough."));
    m_accumulate->setRange(1, 64);
    m_accumulate->setToolTip(tr("The model is changed after so many times \"at once\". Raise it when you lower that."));
    m_rate->setMaximumWidth(90);
    m_rate->setToolTip(tr("How strongly the model is changed. The value given suits most cases."));
    m_quickSteps->setRange(5, 1000);
    m_quickSteps->setValue(20);
    m_quickSteps->setSuffix(tr(" steps"));
    m_quick->setToolTip(tr("Shows within minutes whether everything works, before a run of hours"));
    m_scoreSamples->setRange(0, 100000);
    m_scoreSamples->setToolTip(tr("How many held-out samples the trained model answers afterwards. 200 give a fair "
                                  "impression; for Compare with the Labels take more."));
    m_scoreSplit->addItem(tr("validation"), QStringLiteral("val"));
    m_scoreSplit->addItem(tr("test"), QStringLiteral("test"));
    m_scoreSplit->addItem(tr("training"), QStringLiteral("train"));
    m_scoreSplit->setToolTip(tr("On training samples the scores mean nothing, but comparing them finds wrong labels."));

    auto *numbers = new QHBoxLayout;
    numbers->addWidget(m_epochs);
    numbers->addSpacing(8);
    numbers->addWidget(new QLabel(tr("At once:"), this));
    numbers->addWidget(m_batch);
    numbers->addWidget(new QLabel(tr("×"), this));
    numbers->addWidget(m_accumulate);
    numbers->addSpacing(8);
    numbers->addWidget(new QLabel(tr("Learning rate:"), this));
    numbers->addWidget(m_rate);
    numbers->addStretch();
    auto *extras = new QHBoxLayout;
    extras->addWidget(m_small);
    extras->addSpacing(12);
    extras->addWidget(m_quick);
    extras->addWidget(m_quickSteps);
    extras->addStretch();
    auto *score = new QHBoxLayout;
    score->addWidget(m_scoreSamples);
    score->addWidget(m_scoreSplit);
    score->addWidget(new QLabel(tr("samples"), this));
    score->addStretch();
    auto *pythonRow = new QHBoxLayout;
    auto *findPython = new QPushButton(tr("Choose..."), this);
    m_python->setPlaceholderText(tr("The Python of the training environment"));
    pythonRow->addWidget(m_python, 1);
    pythonRow->addWidget(findPython);

    auto *setup = new QGroupBox(tr("What to train"), this);
    auto *form = new QFormLayout(setup);
    form->addRow(tr("Dataset:"), folderRow);
    form->addRow(QString(), m_folderState);
    form->addRow(tr("Model:"), m_base);
    form->addRow(QString(), m_baseNote);
    form->addRow(tr("Image size:"), m_imageSize);
    form->addRow(tr("Epochs:"), numbers);
    form->addRow(QString(), extras);
    form->addRow(tr("Then score:"), score);
    form->addRow(tr("Python:"), pythonRow);
    form->addRow(QString(), m_pythonState);

    m_scores->setColumnCount(3);
    m_scores->setHorizontalHeaderLabels({tr("Kind of sample"), tr("Samples"), tr("Score")});
    m_scores->verticalHeader()->hide();
    m_scores->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_scores->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_scores->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_scores->setMinimumHeight(110);
    m_log->setReadOnly(true);
    m_log->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_log->setMinimumHeight(70);
    m_log->setPlaceholderText(tr("What the script says"));

    auto *how = new QGroupBox(tr("How it goes"), this);
    auto *howLayout = new QVBoxLayout(how);
    howLayout->addWidget(m_state);
    howLayout->addWidget(m_progress);
    howLayout->addWidget(m_chart, 2);
    howLayout->addWidget(m_scores, 2);
    howLayout->addWidget(m_log, 1);

    m_stopButton->setToolTip(tr("Ends after the step it is at and saves, so that Continue can go on from there"));
    m_continueButton->setToolTip(tr("Goes on from the last checkpoint"));
    m_scoreButton->setToolTip(tr("Lets the trained model answer the samples again, without training"));
    auto *close = new QPushButton(tr("Close"), this);
    close->setToolTip(tr("The training goes on"));
    auto *buttons = new QHBoxLayout;
    for (QPushButton *button : {m_startButton, m_continueButton, m_stopButton, m_scoreButton, m_compareButton})
        buttons->addWidget(button);
    buttons->addStretch();
    buttons->addWidget(close);
    for (QPushButton *button : {choose, write, findPython, m_startButton, m_continueButton, m_stopButton, m_scoreButton,
                                m_compareButton, close}) {
        button->setAutoDefault(false);
    }

    auto *columns = new QHBoxLayout;
    columns->addWidget(setup, 5);
    columns->addWidget(how, 6);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(columns, 1);
    layout->addLayout(buttons);
    resize(1080, 600);

    connect(choose, &QPushButton::clicked, this, &TrainWindow::chooseFolder);
    connect(write, &QPushButton::clicked, this, &TrainWindow::exportRequested);
    connect(m_folder, &QLineEdit::editingFinished, this, [this] { setFolder(m_folder->text().trimmed()); });
    connect(m_base, &QComboBox::currentTextChanged, this, [this](const QString &name) {
        m_baseNote->clear();
        for (const Base &base : m_model ? basesOf(*m_model) : QVector<Base>()) {
            if (name == QLatin1String(base.name)) {
                m_baseNote->setText(QString::fromUtf8(base.note));
                m_small->setChecked(base.fourBit);
                if (base.fourBit)
                    m_batch->setValue(1);
            }
        }
        updateButtons();
    });
    connect(m_quick, &QCheckBox::toggled, this, &TrainWindow::updateButtons);
    connect(m_python, &QLineEdit::editingFinished, this, &TrainWindow::examinePython);
    connect(findPython, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Choose the Python of the Training Environment"),
                                                          QFileInfo(m_python->text()).absolutePath());
        if (!path.isEmpty()) {
            m_python->setText(path);
            examinePython();
        }
    });
    connect(m_startButton, &QPushButton::clicked, this, [this] { start(false); });
    connect(m_continueButton, &QPushButton::clicked, this, [this] { start(true); });
    connect(m_scoreButton, &QPushButton::clicked, this, [this] { start(false, true); });
    connect(m_stopButton, &QPushButton::clicked, this, [this] {
        if (m_run->state() == TrainRun::State::Stopping
            && QMessageBox::question(this, tr("Stop Now"), tr("End it at once? What was learnt since the last checkpoint is lost."))
                   == QMessageBox::Yes) {
            m_run->kill();
        } else if (m_run->state() != TrainRun::State::Stopping) {
            m_run->askToStop();
        }
    });
    connect(m_compareButton, &QPushButton::clicked, this, [this] { emit compareRequested(m_run->progress().answersPath); });
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    connect(m_run, &TrainRun::changed, this, &TrainWindow::showRun);

    QSettings settings;
    settings.beginGroup(kGroup);
    m_epochs->setValue(settings.value(QStringLiteral("epochs"), 3.0).toDouble());
    m_scoreSamples->setValue(settings.value(QStringLiteral("scoreSamples"), 200).toInt());
    const QString folder = settings.value(QStringLiteral("folder")).toString();
    settings.endGroup();
    m_python->setText(TrainRun::findPython());
    examinePython();
    setFolder(QFileInfo::exists(folder) ? folder : QString());
    Theme::applyWindowChrome(this);
}

void TrainWindow::chooseFolder()
{
    const QString folder = QFileDialog::getExistingDirectory(
        this, tr("Choose an Exported Dataset"), m_folder->text().isEmpty() ? RecentPaths::dir(RecentPaths::Exports)
                                                                           : m_folder->text());
    if (!folder.isEmpty())
        setFolder(folder);
}

void TrainWindow::setFolder(const QString &folder)
{
    m_folder->setText(folder);
    m_model = folder.isEmpty() ? std::nullopt : TrainRun::modelIn(folder, &m_script);
    showFolder();
    showModels();
    if (m_model) {
        QSettings().setValue(kGroup + QStringLiteral("/folder"), folder);
        if (!m_run->isActive())
            m_run->attach(QDir(folder).filePath(outputName(*m_model)));
    }
    showRun();
}

void TrainWindow::showFolder()
{
    if (m_folder->text().isEmpty()) {
        m_folderState->setText(tr("Export a dataset for PaliGemma, Gemma 4, Qwen, InternVL or Florence-2 first."));
        return;
    }
    if (!m_model) {
        m_folderState->setText(tr("There is no train.jsonl with its training script here. Export with \"Write a starter "
                                  "training script\" ticked."));
        return;
    }
    const QDir folder(m_folder->text());
    m_folderState->setText(tr("%1: %2 samples to train on, %3 for validation, %4 for testing.")
                               .arg(VlmModels::name(*m_model))
                               .arg(linesIn(folder.filePath(QStringLiteral("train.jsonl"))))
                               .arg(linesIn(folder.filePath(QStringLiteral("val.jsonl"))))
                               .arg(linesIn(folder.filePath(QStringLiteral("test.jsonl")))));
}

void TrainWindow::showModels()
{
    m_base->clear();
    m_imageSize->clear();
    if (!m_model)
        return;
    QSettings settings;
    const QString own = kGroup + QLatin1Char('/') + VlmModels::id(*m_model) + QLatin1Char('/');
    for (const Base &base : basesOf(*m_model))
        m_base->addItem(QString::fromLatin1(base.name));
    // PaliGemma has its size in the model's name, and Florence-2 has only one.
    const bool sized = *m_model != VlmModel::PaliGemma && *m_model != VlmModel::Florence2;
    for (int size : VlmModels::imageSizes(*m_model)) {
        if (sized)
            m_imageSize->addItem(VlmModels::imageSizeText(*m_model, size), size);
    }
    m_imageSize->setEnabled(sized);
    if (!sized)
        m_imageSize->addItem(*m_model == VlmModel::PaliGemma ? tr("given by the model") : tr("768 px"));

    // What the export was made for comes before what was trained with last.
    QFile info(QDir(m_folder->text()).filePath(QStringLiteral("picannotate_export.json")));
    const int exported = info.open(QIODevice::ReadOnly)
                             ? QJsonDocument::fromJson(info.readAll()).object()[QStringLiteral("image_size")].toInt() : 0;
    const int size = exported > 0 ? exported : settings.value(own + QStringLiteral("imageSize"),
                                                              VlmModels::defaultImageSize(*m_model)).toInt();
    if (sized)
        m_imageSize->setCurrentIndex(std::max(0, m_imageSize->findData(size)));
    QString base = settings.value(own + QStringLiteral("base"), QString::fromLatin1(basesOf(*m_model).first().name)).toString();
    if (*m_model == VlmModel::PaliGemma && exported > 0 && !base.endsWith(QStringLiteral("-%1").arg(exported)))
        base = QStringLiteral("google/paligemma2-3b-pt-%1").arg(exported);
    m_base->setCurrentText(base);

    const bool florence = *m_model == VlmModel::Florence2;
    m_batch->setValue(settings.value(own + QStringLiteral("batch"), florence ? 8 : *m_model == VlmModel::PaliGemma ? 4 : 2).toInt());
    m_accumulate->setValue(settings.value(own + QStringLiteral("accumulate"), florence ? 1 : 4).toInt());
    m_rate->setText(settings.value(own + QStringLiteral("rate"), florence ? QStringLiteral("1e-5")
                                                                 : *m_model == VlmModel::Gemma4 ? QStringLiteral("2e-4")
                                                                                                : QStringLiteral("1e-4")).toString());
    m_small->setEnabled(!florence);
}

QStringList TrainWindow::arguments(bool goOn, bool scoreOnly) const
{
    QStringList list{QStringLiteral("--model"), m_base->currentText().trimmed(),
                     QStringLiteral("--epochs"), QString::number(m_epochs->value()),
                     QStringLiteral("--batch"), QString::number(m_batch->value()),
                     QStringLiteral("--grad-accum"), QString::number(m_accumulate->value()),
                     QStringLiteral("--lr"), m_rate->text().trimmed(),
                     QStringLiteral("--eval-samples"), QString::number(m_scoreSamples->value()),
                     QStringLiteral("--eval-split"), m_scoreSplit->currentData().toString()};
    if (*m_model == VlmModel::Qwen || *m_model == VlmModel::Gemma4)
        list << QStringLiteral("--image-tokens") << m_imageSize->currentData().toString();
    else if (*m_model == VlmModel::InternVl)
        list << QStringLiteral("--image-tiles") << m_imageSize->currentData().toString();
    if (m_small->isChecked() && m_small->isEnabled())
        list << QStringLiteral("--qlora");
    if (scoreOnly) {
        list << QStringLiteral("--eval-only");
    } else {
        if (m_quick->isChecked())
            list << QStringLiteral("--steps") << QString::number(m_quickSteps->value());
        if (goOn)
            list << QStringLiteral("--resume");
    }
    return list;
}

void TrainWindow::start(bool goOn, bool scoreOnly)
{
    bool number = false;
    const double rate = m_rate->text().toDouble(&number);
    if (!number || rate <= 0.0 || rate > 1.0) {
        QMessageBox::warning(this, tr("Train a Model"), tr("The learning rate must be a number such as 1e-4."));
        return;
    }
    const QString output = QDir(m_folder->text()).filePath(outputName(*m_model));
    if (!goOn && !scoreOnly && TrainRun::canContinue(output)
        && QMessageBox::question(this, tr("Train a Model"),
                                 tr("This folder holds a trained model already:\n%1\n\nBegin afresh? The new one takes its place. "
                                    "To train the old one further, press Continue.").arg(output)) != QMessageBox::Yes) {
        return;
    }

    QSettings settings;
    settings.setValue(kGroup + QStringLiteral("/epochs"), m_epochs->value());
    settings.setValue(kGroup + QStringLiteral("/scoreSamples"), m_scoreSamples->value());
    const QString own = kGroup + QLatin1Char('/') + VlmModels::id(*m_model) + QLatin1Char('/');
    settings.setValue(own + QStringLiteral("base"), m_base->currentText().trimmed());
    settings.setValue(own + QStringLiteral("batch"), m_batch->value());
    settings.setValue(own + QStringLiteral("accumulate"), m_accumulate->value());
    settings.setValue(own + QStringLiteral("rate"), m_rate->text().trimmed());
    if (m_imageSize->currentData().isValid())
        settings.setValue(own + QStringLiteral("imageSize"), m_imageSize->currentData());

    TrainRun::Setup setup;
    setup.python = m_python->text().trimmed();
    setup.script = m_script;
    setup.output = output;
    setup.arguments = arguments(goOn, scoreOnly);
    if (!goOn && !scoreOnly) {
        // Checkpoints of the run before would be taken for this one's.
        for (const QString &old : QDir(output).entryList({QStringLiteral("checkpoint-*")}, QDir::Dirs))
            QDir(QDir(output).filePath(old)).removeRecursively();
    }
    m_startButton->setEnabled(false);
    m_state->setText(tr("Making room on the graphics card ..."));
    m_makeRoom([this, setup] {
        QString error;
        if (!m_run->start(setup, &error))
            QMessageBox::warning(this, tr("Train a Model"), error);
        showRun();
    });
}

void TrainWindow::examinePython()
{
    const QString python = m_python->text().trimmed();
    m_pythonGood = false;
    if (python.isEmpty()) {
        m_pythonState->setText(tr("None found. The workstation's setup script makes one; or make one yourself, as README.md "
                                  "beside the dataset says, and choose it here."));
        updateButtons();
        return;
    }
    m_pythonState->setText(tr("Looking at it ..."));
    TrainRun::examine(python, this, [this, python](const QJsonObject &found) {
        if (python != m_python->text().trimmed())
            return;
        const QJsonArray missing = found[QStringLiteral("missing")].toArray();
        QStringList names;
        for (const QJsonValue &one : missing)
            names << one.toString();
        const QString gpu = found[QStringLiteral("gpu")].toString();
        m_fourBit = found[QStringLiteral("four_bit")].toBool();
        QString text;
        if (found.contains(QStringLiteral("error"))) {
            text = found[QStringLiteral("error")].toString();
        } else if (!names.isEmpty()) {
            text = tr("Python %1 has no %2. Install what requirements.txt beside the dataset lists.")
                       .arg(found[QStringLiteral("python")].toString(), names.join(QStringLiteral(", ")));
        } else {
            m_pythonGood = true;
            TrainRun::rememberPython(python);
            text = tr("Python %1, PyTorch %2, ").arg(found[QStringLiteral("python")].toString(), found[QStringLiteral("torch")].toString())
                   + (gpu.isEmpty() ? tr("no NVIDIA card: training on the processor is only good for trying things out.")
                                    : tr("%1 with %2 GB.").arg(gpu).arg(found[QStringLiteral("gpu_gb")].toDouble()));
            if (found.contains(QStringLiteral("gpu_error")))
                text += QLatin1Char(' ') + TrainRun::explain(found[QStringLiteral("gpu_error")].toString());
        }
        m_pythonState->setText(text);
        updateButtons();
    });
    updateButtons();
}

void TrainWindow::updateButtons()
{
    const bool active = m_run->isActive();
    const QString output = m_model ? QDir(m_folder->text()).filePath(outputName(*m_model)) : QString();
    const bool ready = !active && m_model && m_pythonGood && !m_base->currentText().trimmed().isEmpty();
    m_quickSteps->setEnabled(m_quick->isChecked());
    m_startButton->setEnabled(ready);
    m_startButton->setToolTip(!m_model ? tr("Choose a dataset first") : !m_pythonGood ? tr("Choose a Python that has PyTorch") : QString());
    m_continueButton->setEnabled(ready && TrainRun::canContinue(output));
    const bool trained = m_model && (QFileInfo::exists(QDir(output).filePath(QStringLiteral("adapter_config.json")))
                                     || QFileInfo::exists(QDir(output).filePath(QStringLiteral("model.safetensors"))));
    m_scoreButton->setEnabled(ready && trained);
    m_stopButton->setEnabled(active);
    m_stopButton->setText(m_run->state() == TrainRun::State::Stopping ? tr("Stop Now") : tr("Stop"));
    m_compareButton->setEnabled(!m_run->progress().answersPath.isEmpty());
    for (QWidget *widget : {static_cast<QWidget *>(m_folder), static_cast<QWidget *>(m_base)})
        widget->setEnabled(!active);
}

void TrainWindow::showRun()
{
    using State = TrainRun::State;
    const TrainRun::Progress &p = m_run->progress();
    const QString where = p.gpu.isEmpty() ? tr("the processor") : p.gpu;
    QString text;
    int value = 0, most = 100;
    switch (m_run->state()) {
    case State::Nothing:
        text = tr("Nothing is being trained.");
        break;
    case State::Starting:
        text = p.model.isEmpty() ? tr("Starting. The first time, the model is downloaded: that can take long.")
                                 : tr("%1 on %2: getting ready.").arg(p.model, where);
        if (!m_run->latest().isEmpty())
            text += QLatin1Char('\n') + m_run->latest().right(160);
        most = 0;   // busy
        break;
    case State::Training:
    case State::Stopping: {
        value = p.step;
        most = std::max(1, p.steps);
        text = tr("%1 on %2. Step %3 of %4").arg(p.model, where).arg(p.step).arg(p.steps);
        if (!p.loss.isEmpty())
            text += tr(", loss %1").arg(p.loss.last().y(), 0, 'f', 3);
        if (m_run->secondsLeft() > 0)
            text += tr(", about %1 left").arg(durationText(m_run->secondsLeft()));
        if (p.gpuUsedGb > 0)
            text += tr(". Memory: %1 of %2 GB").arg(p.gpuUsedGb, 0, 'f', 1).arg(p.gpuTotalGb, 0, 'f', 0);
        text += QLatin1Char('.');
        if (m_run->state() == State::Stopping)
            text += tr("\nStopping: it saves what it has learnt.");
        break;
    }
    case State::Scoring:
        value = p.scored;
        most = std::max(1, p.toScore);
        text = tr("Trained. Now it answers the held-out samples: %1 of %2.").arg(p.scored).arg(p.toScore);
        break;
    case State::Done:
        value = most;
        text = tr("Done. The trained model is in %1.").arg(QDir::toNativeSeparators(m_run->output()));
        if (p.scores.isEmpty())
            text += QLatin1Char(' ') + tr("There were no held-out samples to score it with.");
        break;
    case State::Stopped:
        text = TrainRun::canContinue(m_run->output()) ? tr("Stopped at step %1. Continue goes on from there.").arg(p.step)
                                                      : tr("Stopped.");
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
    m_chart->setLoss(p.loss, p.steps);

    m_scores->setRowCount(int(p.scores.size()));
    for (int row = 0; row < p.scores.size(); ++row) {
        const TrainRun::Score &score = p.scores.at(row);
        m_scores->setItem(row, 0, new QTableWidgetItem(score.task));
        m_scores->setItem(row, 1, new QTableWidgetItem(QString::number(score.samples)));
        m_scores->setItem(row, 2, new QTableWidgetItem(score.text));
    }
    if (m_log->toPlainText() != m_run->log().trimmed()) {
        m_log->setPlainText(m_run->log().trimmed());
        m_log->verticalScrollBar()->setValue(m_log->verticalScrollBar()->maximum());
    }
    updateButtons();
}
