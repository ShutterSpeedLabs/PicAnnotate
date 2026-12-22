#ifndef AGENTSDIALOG_H
#define AGENTSDIALOG_H

#include <QDialog>

class McpHost;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;

// AI > Agents (MCP): lets agents in, says which folders they may use, and
// gives the text each agent program needs to connect. Changes apply at once.
class AgentsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit AgentsDialog(McpHost *host, QWidget *parent = nullptr);

    // What `agent` needs to connect; empty agent list order as in agents().
    static QStringList agents();
    static QString connectText(const QString &agent, const McpHost *host, bool showKey);

private:
    void applyNow();
    void refresh();
    void refreshConnect();
    void addFolder();
    void removeFolder();
    void storeFolders();

    McpHost *m_host;
    QCheckBox *m_enabled;
    QLabel *m_status;
    QListWidget *m_folders;
    QPushButton *m_removeFolder;
    QComboBox *m_agent;
    QLabel *m_how;
    QPlainTextEdit *m_text;
    QCheckBox *m_network;
    QLabel *m_networkNote;
    QSpinBox *m_port;
    QLineEdit *m_key;
};

#endif // AGENTSDIALOG_H
