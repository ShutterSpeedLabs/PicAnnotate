#ifndef TSNE_H
#define TSNE_H

#include <QPointF>
#include <QVector>

#include <functional>
#include <vector>

// Lays points of many dimensions out on a plane so that neighbours stay neighbours: t-SNE,
// with the approximation of Barnes and Hut that makes it work for thousands of points
// (van der Maaten, 2014). Written for this program.
namespace Tsne {

struct Options
{
    double perplexity = 30.0;     // about how many neighbours count
    int steps = 500;
    double theta = 0.5;           // how far away points are taken together
    quint32 seed = 7;             // the same points and seed give the same picture
    // Returning false stops; the picture so far is returned.
    std::function<bool(int step, int steps)> progress;
};

// `values` has `count` rows of `length` numbers. The result lies within 0 to 1.
QVector<QPointF> layOut(const std::vector<float> &values, int count, int length, const Options &options);

// The first `keep` main directions of the rows, `count` x `keep` numbers. Less to compare,
// and less noise.
std::vector<float> mainDirections(const std::vector<float> &values, int count, int length, int keep, quint32 seed = 7);

} // namespace Tsne

#endif // TSNE_H
