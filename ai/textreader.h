#ifndef TEXTREADER_H
#define TEXTREADER_H

#include "onnxsession.h"

#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVector>

#include <opencv2/core.hpp>

#include <memory>

class RemoteModel;

// Reads the text in an image: PP-OCRv5 by PaddlePaddle (Apache-2.0), one network
// that finds the lines and one that reads them. The one built in reads Hindi and
// other languages in the Devanagari script, and English.
//
// Signs, printed pages and screens read well; handwriting only when it is neat.
// Lines may be tilted or run upwards, but not be upside down.
class TextReader
{
public:
    struct Line
    {
        QVector<QPointF> corners;   // four, in image pixels, clockwise from where reading starts
        QString text;
        double score = 0.0;         // how sure the reader is of the words, 0 to 1
    };

    struct Config
    {
        QString finderPath;
        QString readerPath;
        QString lettersPath;        // the reader's "inference.yml", with its list of letters
        ExecutionProvider provider = ExecutionProvider::Cpu;
    };

    struct Options
    {
        double leastScore = 0.6;    // lines read less surely are left out
        int longestSide = 1600;     // larger images are made this small to find the lines
    };

    bool load(const Config &config, QString *error);
    bool isLoaded() const { return m_there || (m_finder.isLoaded() && m_reader.isLoaded()); }
    ExecutionProvider activeProvider() const;

    // The lines in `image` (BGR, 8 bit) in the order they are read. An image without
    // text gives none, and no error.
    QVector<Line> read(const cv::Mat &image, const Options &options, QString *error);

    // The lines as one text: a row of the image per line of text.
    static QString joined(const QVector<Line> &lines);

    // "hi" when the text is mostly in Devanagari, "en" otherwise.
    static QString languageOf(const QString &text);

    // Rows from top to bottom, each from left to right; columns of running text one
    // after the other. Apart from the networks, to test.
    static void sortForReading(QVector<Line> *lines);

    // The letters in the order the network numbers them, without its first ("nothing").
    static QStringList readLetters(const QString &path, QString *error);

private:
    QVector<QVector<QPointF>> findLines(const cv::Mat &image, const Options &options, QString *error);
    bool readLines(const cv::Mat &image, QVector<Line> *lines, QString *error);

    std::shared_ptr<RemoteModel> m_there;    // while it runs on another computer
    OnnxSession m_finder;
    OnnxSession m_reader;
    QStringList m_letters;
};

#endif // TEXTREADER_H
