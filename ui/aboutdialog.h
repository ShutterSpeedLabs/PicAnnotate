#ifndef ABOUTDIALOG_H
#define ABOUTDIALOG_H

#include <QDialog>

class QLabel;

// Help > About: the wordmark, version and tagline, then the libraries in use.
class AboutDialog : public QDialog
{
    Q_OBJECT
public:
    // `detailsHtml` is the rich-text block under the tagline (library versions
    // and what each is used for).
    explicit AboutDialog(const QString &detailsHtml, QWidget *parent = nullptr);

    QLabel *wordmarkLabel() const { return m_wordmark; }

private:
    QLabel *m_wordmark = nullptr;
};

#endif // ABOUTDIALOG_H
