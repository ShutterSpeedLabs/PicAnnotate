#ifndef PREFERENCESDIALOG_H
#define PREFERENCESDIALOG_H

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QSpinBox;
class RunOnWidget;

// The settings that were previously either hardcoded or only reachable from
// inside another dialog.
//
// Writes on accept() and nowhere else, so Cancel really cancels. The execution
// provider is read and written through ModelManager's own accessors rather than
// its QSettings key, so this dialog and the Model Manager cannot end up holding
// two different opinions about it.
class PreferencesDialog : public QDialog
{
    Q_OBJECT
public:
    explicit PreferencesDialog(QWidget *parent = nullptr);

    void accept() override;

private:
    void load();

    QCheckBox *m_autoSaveCheck;
    QSpinBox *m_autoSaveInterval;
    QCheckBox *m_keepPredictions;

    QCheckBox *m_showShapes;
    QCheckBox *m_showLabels;
    QCheckBox *m_showKeypointNames;
    QCheckBox *m_restoreLayout;
    QComboBox *m_wheelAction;
    QCheckBox *m_clampShapes;
    QCheckBox *m_askClass;
    QSpinBox *m_frameCache;

    QDoubleSpinBox *m_confidence;
    QDoubleSpinBox *m_nms;
    QCheckBox *m_inParts;

    RunOnWidget *m_runOn;
};

#endif // PREFERENCESDIALOG_H
