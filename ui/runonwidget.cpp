#include "runonwidget.h"

#include "../ai/graphicscards.h"
#include "../ai/gputrials.h"
#include "../ai/modelmanager.h"
#include "../ai/onnxsession.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

RunOnWidget::RunOnWidget(QWidget *parent)
    : QWidget(parent)
    , m_choice(new QComboBox(this))
    , m_try(new QPushButton(tr("Try the Card"), this))
    , m_note(new QLabel(this))
{
    m_choice->addItem(tr("Automatic"), QStringLiteral("auto"));
    for (ExecutionProvider provider : OnnxSession::availableProviders())
        m_choice->addItem(executionProviderDisplayName(provider), executionProviderToString(provider));
    m_choice->setToolTip(tr("Automatic takes the fastest that was found to work"));
    m_try->setToolTip(tr("Runs the built-in models on the graphics card in a program of its own and compares the "
                         "results with the processor's"));
    m_try->setAutoDefault(false);
    m_note->setWordWrap(true);
    m_note->setStyleSheet(QStringLiteral("color: gray;"));
    m_note->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto *row = new QHBoxLayout;
    row->addWidget(m_choice, 1);
    row->addWidget(m_try);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(row);
    layout->addWidget(m_note);

    // activated(), not currentIndexChanged(): only what the user does.
    connect(m_choice, &QComboBox::activated, this, [this] { emit chosen(choice()); });
    connect(m_try, &QPushButton::clicked, this, &RunOnWidget::tryCard);
    connect(&GpuTrials::instance(), &GpuTrials::started, this, &RunOnWidget::showState);
    connect(&GpuTrials::instance(), &GpuTrials::finished, this, &RunOnWidget::showState);

    setChoice(ModelManager::instance().providerChoice());
    if (!ModelManager::onnxRuntimeAvailable())
        m_choice->setEnabled(false);
    showState();
}

QString RunOnWidget::choice() const
{
    return m_choice->currentData().toString();
}

void RunOnWidget::setChoice(const QString &choice)
{
    m_choice->setCurrentIndex(std::max(0, m_choice->findData(choice)));
}

void RunOnWidget::tryCard()
{
    for (ExecutionProvider provider : OnnxSession::availableProviders())
        GpuTrials::instance().start(provider);
}

void RunOnWidget::showState()
{
    const QList<ExecutionProvider> providers = OnnxSession::availableProviders();
    m_try->setVisible(providers.size() > 1);
    m_try->setEnabled(!GpuTrials::instance().isRunning());

    QStringList lines;
    if (!ModelManager::onnxRuntimeAvailable()) {
        lines << tr("This build has no ONNX Runtime: only YOLO works, on the processor.");
    } else if (providers.size() < 2) {
        lines << tr("This copy of PicAnnotate has no part for graphics cards. Models run on the processor.");
    } else {
        QStringList cards;
        for (const GraphicsCard &card : GraphicsCards::list())
            cards << card.describe();
        lines << (cards.isEmpty() ? tr("No graphics card was found.") : cards.join(QStringLiteral(", ")));
        bool risky = false;
        for (ExecutionProvider provider : providers) {
            if (provider == ExecutionProvider::Cpu)
                continue;
            if (GpuTrials::instance().isRunning() && GpuTrials::instance().running() == provider) {
                lines << tr("%1: being tried. This can take a minute.").arg(executionProviderDisplayName(provider));
                continue;
            }
            const GpuTrial trial = GpuTrials::result(provider);
            // Why it was not is worth more than that it was not.
            if (trial.state == GpuTrial::State::NotTried && !GraphicsCards::risk().isEmpty())
                risky = true;
            else
                lines << GpuTrials::describe(provider, trial);
        }
        if (risky)
            lines << GraphicsCards::risk();
        lines << tr("Now in use: %1.").arg(executionProviderDisplayName(ModelManager::instance().preferredProvider()));
    }
    m_note->setText(lines.join(QLatin1Char('\n')));
}
