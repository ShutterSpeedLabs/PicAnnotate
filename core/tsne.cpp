#include "tsne.h"

#include <QThreadPool>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <numeric>
#include <random>

namespace Tsne {

namespace {

// work(first, last) for parts of 0 ... count, on all cores.
template<typename Work>
void inParts(int count, const Work &work)
{
    const int threads = std::clamp(QThread::idealThreadCount(), 1, 16);
    const int part = std::max(64, (count + threads - 1) / threads);
    std::vector<std::unique_ptr<QThread>> running;
    for (int first = part; first < count; first += part) {
        const int last = std::min(count, first + part);
        running.emplace_back(QThread::create([&work, first, last] { work(first, last); }));
        running.back()->start();
    }
    work(0, std::min(count, part));
    for (const auto &thread : running)
        thread->wait();
}

// Numbers that are the same with every compiler, unlike the standard's distributions.
class Random
{
public:
    explicit Random(quint32 seed) : m_engine(seed) {}
    double flat() { return (double(m_engine()) + 0.5) / 4294967296.0; }
    double normal() { return std::sqrt(-2.0 * std::log(flat())) * std::cos(6.283185307179586 * flat()); }

private:
    std::mt19937 m_engine;
};

struct Cell
{
    double x = 0.0, y = 0.0;         // the middle of its points
    double left = 0.0, top = 0.0, side = 0.0;
    int points = 0;
    int first = -1;                  // the first of four children, or -1
    int point = -1;                  // the only point in it
};

class Tree
{
public:
    explicit Tree(const std::vector<double> &places)
    {
        const size_t count = places.size() / 2;
        double left = places[0], right = left, top = places[1], bottom = top;
        for (size_t i = 0; i < count; ++i) {
            left = std::min(left, places[2 * i]);
            right = std::max(right, places[2 * i]);
            top = std::min(top, places[2 * i + 1]);
            bottom = std::max(bottom, places[2 * i + 1]);
        }
        m_cells.reserve(count * 3);
        m_cells.push_back({});
        m_cells[0].left = left;
        m_cells[0].top = top;
        m_cells[0].side = std::max({right - left, bottom - top, 1e-9}) * 1.0001;
        for (size_t i = 0; i < count; ++i)
            insert(int(i), places[2 * i], places[2 * i + 1]);
    }

    // What pushes a point at x, y away; returns its share of the sum over all pairs.
    double push(double x, double y, double theta, double *fx, double *fy) const
    {
        double sum = 0.0;
        int stack[256];
        int depth = 0;
        stack[depth++] = 0;
        while (depth > 0) {
            const Cell &cell = m_cells[size_t(stack[--depth])];
            if (cell.points == 0)
                continue;
            const double dx = x - cell.x;
            const double dy = y - cell.y;
            const double square = dx * dx + dy * dy;
            if (cell.first < 0 || cell.side * cell.side < theta * theta * square) {
                if (square < 1e-18 && cell.points == 1)
                    continue;   // the point itself
                const double q = 1.0 / (1.0 + square);
                const double many = cell.points * q;
                sum += many;
                *fx += many * q * dx;
                *fy += many * q * dy;
            } else if (depth + 4 <= 256) {
                for (int k = 0; k < 4; ++k)
                    stack[depth++] = cell.first + k;
            }
        }
        return sum;
    }

private:
    void insert(int point, double x, double y)
    {
        int at = 0;
        for (int depth = 0;; ++depth) {
            Cell &cell = m_cells[size_t(at)];
            cell.x = (cell.x * cell.points + x) / (cell.points + 1);
            cell.y = (cell.y * cell.points + y) / (cell.points + 1);
            ++cell.points;
            if (cell.points == 1) {
                cell.point = point;
                m_places.resize(std::max(m_places.size(), size_t(point) + 1));
                m_places[size_t(point)] = {x, y};
                return;
            }
            if (cell.first < 0) {
                if (depth > 48) {   // points at the same place stay together
                    m_places.resize(std::max(m_places.size(), size_t(point) + 1));
                    m_places[size_t(point)] = {x, y};
                    return;
                }
                split(at);
            }
            at = childOf(at, x, y);
        }
    }

    int childOf(int at, double x, double y) const
    {
        const Cell &cell = m_cells[size_t(at)];
        const double half = cell.side / 2.0;
        return cell.first + (x >= cell.left + half ? 1 : 0) + (y >= cell.top + half ? 2 : 0);
    }

    void split(int at)
    {
        const int first = int(m_cells.size());
        const Cell parent = m_cells[size_t(at)];
        const double half = parent.side / 2.0;
        for (int k = 0; k < 4; ++k) {
            Cell child;
            child.left = parent.left + (k & 1 ? half : 0.0);
            child.top = parent.top + (k & 2 ? half : 0.0);
            child.side = half;
            m_cells.push_back(child);
        }
        m_cells[size_t(at)].first = first;
        if (parent.point >= 0) {
            const auto [x, y] = m_places[size_t(parent.point)];
            Cell &child = m_cells[size_t(childOf(at, x, y))];
            child.x = x;
            child.y = y;
            child.points = 1;
            child.point = parent.point;
            m_cells[size_t(at)].point = -1;
        }
    }

    std::vector<Cell> m_cells;
    std::vector<std::pair<double, double>> m_places;
};

} // namespace

std::vector<float> mainDirections(const std::vector<float> &values, int count, int length, int keep, quint32 seed)
{
    keep = std::min({keep, length, count});
    if (keep <= 0)
        return {};
    std::vector<double> middle(size_t(length), 0.0);
    for (int i = 0; i < count; ++i) {
        for (int k = 0; k < length; ++k)
            middle[size_t(k)] += double(values[size_t(i) * size_t(length) + size_t(k)]) / count;
    }
    std::vector<float> centred(values.size());
    for (int i = 0; i < count; ++i) {
        for (int k = 0; k < length; ++k)
            centred[size_t(i) * size_t(length) + size_t(k)] = float(double(values[size_t(i) * size_t(length) + size_t(k)]) - middle[size_t(k)]);
    }
    // Random directions, turned towards the main ones a few times (Halko and others, 2011).
    Random random(seed);
    std::vector<std::vector<double>> directions(static_cast<size_t>(keep), std::vector<double>(static_cast<size_t>(length)));
    for (auto &direction : directions) {
        for (double &value : direction)
            value = random.normal();
    }
    const auto straighten = [&] {
        for (size_t a = 0; a < directions.size(); ++a) {
            for (int twice = 0; twice < 2; ++twice) {
                for (size_t b = 0; b < a; ++b) {
                    const double shared = std::inner_product(directions[a].begin(), directions[a].end(), directions[b].begin(), 0.0);
                    for (int k = 0; k < length; ++k)
                        directions[a][size_t(k)] -= shared * directions[b][size_t(k)];
                }
            }
            const double size = std::sqrt(std::inner_product(directions[a].begin(), directions[a].end(), directions[a].begin(), 0.0));
            for (double &value : directions[a])
                value = size > 1e-12 ? value / size : 0.0;
        }
    };
    std::vector<float> projected(size_t(count) * size_t(keep));
    const auto project = [&] {
        inParts(count, [&](int first, int last) {
            for (int i = first; i < last; ++i) {
                const float *row = centred.data() + size_t(i) * size_t(length);
                for (int d = 0; d < keep; ++d) {
                    double sum = 0.0;
                    for (int k = 0; k < length; ++k)
                        sum += double(row[k]) * directions[size_t(d)][size_t(k)];
                    projected[size_t(i) * size_t(keep) + size_t(d)] = float(sum);
                }
            }
        });
    };
    straighten();
    for (int turn = 0; turn < 4; ++turn) {
        project();
        inParts(keep, [&](int first, int last) {
            for (int d = first; d < last; ++d) {
                std::vector<double> sum(size_t(length), 0.0);
                for (int i = 0; i < count; ++i) {
                    const double weight = double(projected[size_t(i) * size_t(keep) + size_t(d)]);
                    const float *row = centred.data() + size_t(i) * size_t(length);
                    for (int k = 0; k < length; ++k)
                        sum[size_t(k)] += weight * double(row[k]);
                }
                directions[size_t(d)] = std::move(sum);
            }
        });
        straighten();
    }
    project();
    return projected;
}

QVector<QPointF> layOut(const std::vector<float> &values, int count, int length, const Options &options)
{
    if (count <= 0 || length <= 0 || values.size() < size_t(count) * size_t(length))
        return {};
    if (count == 1)
        return {QPointF(0.5, 0.5)};
    const int neighbours = std::min(count - 1, int(3.0 * options.perplexity));
    const double perplexity = std::min(options.perplexity, std::max(1.0, (count - 1) / 3.0));

    // How near each point is to its nearest ones, as probabilities.
    std::vector<int> nearest(size_t(count) * size_t(neighbours));
    std::vector<double> near(size_t(count) * size_t(neighbours));
    inParts(count, [&](int first, int last) {
        std::vector<std::pair<float, int>> away(static_cast<size_t>(count));
        for (int i = first; i < last; ++i) {
            const float *a = values.data() + size_t(i) * size_t(length);
            for (int j = 0; j < count; ++j) {
                const float *b = values.data() + size_t(j) * size_t(length);
                float sum = 0.0f;
                for (int k = 0; k < length; ++k)
                    sum += (a[k] - b[k]) * (a[k] - b[k]);
                away[size_t(j)] = {j == i ? std::numeric_limits<float>::infinity() : sum, j};
            }
            std::partial_sort(away.begin(), away.begin() + neighbours, away.end());
            const double closest = double(away[0].first);
            double precision = 1.0, least = 0.0, most = std::numeric_limits<double>::infinity();
            // Precision for which the neighbours count as many as `perplexity` says.
            const double farthest = double(away[size_t(neighbours) - 1].first) - closest;
            precision = farthest > 0.0 ? 1.0 / farthest : 1.0;
            double *p = near.data() + size_t(i) * size_t(neighbours);
            for (int turn = 0; turn < 60; ++turn) {
                double sum = 0.0, weighted = 0.0;
                for (int k = 0; k < neighbours; ++k) {
                    const double d = double(away[size_t(k)].first) - closest;
                    p[k] = std::exp(-precision * d);
                    sum += p[k];
                    weighted += precision * d * p[k];
                }
                const double entropy = weighted / sum + std::log(sum);
                for (int k = 0; k < neighbours; ++k)
                    p[k] /= sum;
                const double off = entropy - std::log(perplexity);
                if (std::abs(off) < 1e-5)
                    break;
                if (off > 0.0) {
                    least = precision;
                    precision = std::isinf(most) ? precision * 2.0 : (precision + most) / 2.0;
                } else {
                    most = precision;
                    precision = (precision + least) / 2.0;
                }
            }
            for (int k = 0; k < neighbours; ++k)
                nearest[size_t(i) * size_t(neighbours) + size_t(k)] = away[size_t(k)].second;
        }
    });

    // Both ways: i near j, or j near i.
    std::vector<std::vector<std::pair<int, double>>> pull(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        for (int k = 0; k < neighbours; ++k) {
            const int j = nearest[size_t(i) * size_t(neighbours) + size_t(k)];
            const double half = near[size_t(i) * size_t(neighbours) + size_t(k)] / (2.0 * count);
            pull[size_t(i)].push_back({j, half});
            pull[size_t(j)].push_back({i, half});
        }
    }
    for (auto &row : pull) {
        std::sort(row.begin(), row.end());
        size_t kept = 0;
        for (size_t k = 0; k < row.size(); ++k) {
            if (kept > 0 && row[kept - 1].first == row[k].first)
                row[kept - 1].second += row[k].second;
            else
                row[kept++] = row[k];
        }
        row.resize(kept);
    }

    Random random(options.seed);
    std::vector<double> places(size_t(count) * 2), moved(size_t(count) * 2, 0.0), gains(size_t(count) * 2, 1.0), force(size_t(count) * 2);
    for (double &value : places)
        value = 1e-4 * random.normal();
    const double rate = std::max(50.0, count / 12.0 / 4.0);
    const int early = std::min(250, options.steps / 2);
    for (int step = 0; step < options.steps; ++step) {
        if (options.progress && step % 10 == 0 && !options.progress(step, options.steps))
            break;
        const double pulling = step < early ? 12.0 : 1.0;
        const double momentum = step < early ? 0.5 : 0.8;
        const Tree tree(places);
        std::vector<double> sums(static_cast<size_t>(count));
        std::vector<double> pushed(size_t(count) * 2);
        inParts(count, [&](int first, int last) {
            for (int i = first; i < last; ++i) {
                double fx = 0.0, fy = 0.0;
                sums[size_t(i)] = tree.push(places[2 * size_t(i)], places[2 * size_t(i) + 1], options.theta, &fx, &fy);
                pushed[2 * size_t(i)] = fx;
                pushed[2 * size_t(i) + 1] = fy;
                double px = 0.0, py = 0.0;
                for (const auto &[j, p] : pull[size_t(i)]) {
                    const double dx = places[2 * size_t(i)] - places[2 * size_t(j)];
                    const double dy = places[2 * size_t(i) + 1] - places[2 * size_t(j) + 1];
                    const double q = p * pulling / (1.0 + dx * dx + dy * dy);
                    px += q * dx;
                    py += q * dy;
                }
                force[2 * size_t(i)] = px;
                force[2 * size_t(i) + 1] = py;
            }
        });
        const double all = std::max(1e-12, std::accumulate(sums.begin(), sums.end(), 0.0));
        for (size_t k = 0; k < places.size(); ++k) {
            const double gradient = 4.0 * (force[k] - pushed[k] / all);
            gains[k] = std::max(0.01, (gradient > 0.0) != (moved[k] > 0.0) ? gains[k] + 0.2 : gains[k] * 0.8);
            moved[k] = momentum * moved[k] - rate * gains[k] * gradient;
            places[k] += moved[k];
        }
    }

    double left = places[0], right = left, top = places[1], bottom = top;
    for (int i = 0; i < count; ++i) {
        left = std::min(left, places[2 * size_t(i)]);
        right = std::max(right, places[2 * size_t(i)]);
        top = std::min(top, places[2 * size_t(i) + 1]);
        bottom = std::max(bottom, places[2 * size_t(i) + 1]);
    }
    const double side = std::max({right - left, bottom - top, 1e-12});
    QVector<QPointF> out;
    out.reserve(count);
    for (int i = 0; i < count; ++i) {
        out.append({0.5 + (places[2 * size_t(i)] - (left + right) / 2.0) / side, 0.5 + (places[2 * size_t(i) + 1] - (top + bottom) / 2.0) / side});
    }
    return out;
}

} // namespace Tsne
