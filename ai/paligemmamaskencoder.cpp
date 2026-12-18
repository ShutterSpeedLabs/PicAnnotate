#include "paligemmamaskencoder.h"

#include <QDataStream>
#include <QFile>
#include <QHash>

#include <algorithm>
#include <cstring>
#include <limits>

namespace {

struct Tensor
{
    QVector<quint32> dims;
    QByteArray data;   // float32, little-endian, C order
};

bool readPgvq(const QString &path, QHash<QString, Tensor> *tensors, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QObject::tr("Could not open %1.").arg(path);
        return false;
    }
    QDataStream in(&file);
    in.setByteOrder(QDataStream::LittleEndian);

    char magic[4] = {};
    if (in.readRawData(magic, 4) != 4 || QByteArray(magic, 4) != "PGVQ") {
        *error = QObject::tr("%1 is not a PaliGemma mask encoder file (.pgvq). Convert "
                             "vae-oid.npz with tools/paligemma_mask_encoder.py.").arg(path);
        return false;
    }
    quint32 version = 0;
    quint32 count = 0;
    in >> version >> count;
    if (version != 1 || count > 256) {
        *error = QObject::tr("Unsupported .pgvq file (version %1).").arg(version);
        return false;
    }
    for (quint32 t = 0; t < count; ++t) {
        quint16 nameLength = 0;
        in >> nameLength;
        QByteArray name(nameLength, Qt::Uninitialized);
        if (in.readRawData(name.data(), nameLength) != nameLength)
            break;
        quint8 ndim = 0;
        in >> ndim;
        Tensor tensor;
        quint64 elements = 1;
        for (quint8 d = 0; d < ndim; ++d) {
            quint32 dim = 0;
            in >> dim;
            tensor.dims.append(dim);
            elements *= dim;
        }
        if (elements > (1u << 26)) {
            *error = QObject::tr("Implausibly large tensor in %1.").arg(path);
            return false;
        }
        tensor.data.resize(qsizetype(elements * 4));
        if (in.readRawData(tensor.data.data(), int(tensor.data.size())) != tensor.data.size()) {
            *error = QObject::tr("%1 is truncated.").arg(path);
            return false;
        }
        tensors->insert(QString::fromUtf8(name), tensor);
    }
    if (in.status() != QDataStream::Ok) {
        *error = QObject::tr("%1 is truncated.").arg(path);
        return false;
    }
    return true;
}

cv::Mat floats(const Tensor &tensor, int rows, int cols)
{
    cv::Mat m(rows, cols, CV_32F);
    std::memcpy(m.data, tensor.data.constData(), size_t(rows) * size_t(cols) * 4);
    return m;
}

// TensorFlow "SAME": output ceil(size / stride), padding split with the
// smaller half first.
void samePads(int size, int kernel, int stride, int *out, int *before)
{
    *out = (size + stride - 1) / stride;
    const int total = std::max((*out - 1) * stride + kernel - size, 0);
    *before = total / 2;
}

} // namespace

bool PaliGemmaMaskEncoder::load(const QString &path, QString *error)
{
    QString scratch;
    QString &err = error ? *error : scratch;
    QHash<QString, Tensor> tensors;
    if (!readPgvq(path, &tensors, &err))
        return false;

    const auto loadConv = [&](const QString &name, Conv *conv, int expectedIn) {
        const Tensor weight = tensors.value(name + QStringLiteral(".weight"));
        const Tensor bias = tensors.value(name + QStringLiteral(".bias"));
        if (weight.dims.size() != 4 || bias.dims.size() != 1 || bias.dims.at(0) != weight.dims.at(0)) {
            err = QObject::tr("The mask encoder file has no usable %1.").arg(name);
            return false;
        }
        conv->out = int(weight.dims.at(0));
        conv->in = int(weight.dims.at(1));
        conv->kh = int(weight.dims.at(2));
        conv->kw = int(weight.dims.at(3));
        if (expectedIn > 0 && conv->in != expectedIn) {
            err = QObject::tr("%1 expects %2 channels but gets %3.").arg(name).arg(conv->in).arg(expectedIn);
            return false;
        }
        conv->weight = floats(weight, conv->out, conv->in * conv->kh * conv->kw);
        conv->bias = floats(bias, conv->out, 1);
        return true;
    };

    int channels = 1;
    for (int i = 0; i < 4; ++i) {
        if (!loadConv(QStringLiteral("encoder.%1").arg(2 * i), &m_down[i], channels))
            return false;
        channels = m_down[i].out;
    }
    for (int b = 0; b < 2; ++b) {
        const QString block = QStringLiteral("encoder.%1.net").arg(8 + b);
        int blockChannels = channels;
        for (int c = 0; c < 3; ++c) {
            if (!loadConv(block + QStringLiteral(".%1").arg(2 * c), &m_res[b][c], blockChannels))
                return false;
            blockChannels = m_res[b][c].out;
        }
        if (blockChannels != channels) {
            err = QObject::tr("Residual block %1 changes the channel count.").arg(8 + b);
            return false;
        }
    }
    if (!loadConv(QStringLiteral("encoder.10"), &m_last, channels))
        return false;

    const Tensor codebook = tensors.value(QStringLiteral("_vq_vae._embedding"));
    if (codebook.dims.size() != 2 || int(codebook.dims.at(1)) != m_last.out) {
        err = QObject::tr("The codebook does not match the encoder's output.");
        return false;
    }
    m_codebook = floats(codebook, int(codebook.dims.at(0)), int(codebook.dims.at(1)));
    return true;
}

cv::Mat PaliGemmaMaskEncoder::convSame(const cv::Mat &x, int h, int w, const Conv &conv, int stride,
                                       int *outH, int *outW)
{
    int oh = 0, ow = 0, top = 0, left = 0;
    samePads(h, conv.kh, stride, &oh, &top);
    samePads(w, conv.kw, stride, &ow, &left);

    // im2col: one column per output position, rows ordered (channel, ky, kx)
    // to match the OIHW kernel flattened row by row.
    cv::Mat columns(conv.in * conv.kh * conv.kw, oh * ow, CV_32F, cv::Scalar(0));
    for (int c = 0; c < conv.in; ++c) {
        const float *plane = x.ptr<float>(c);
        for (int ky = 0; ky < conv.kh; ++ky) {
            for (int kx = 0; kx < conv.kw; ++kx) {
                float *row = columns.ptr<float>((c * conv.kh + ky) * conv.kw + kx);
                for (int oy = 0; oy < oh; ++oy) {
                    const int iy = oy * stride + ky - top;
                    if (iy < 0 || iy >= h)
                        continue;
                    for (int ox = 0; ox < ow; ++ox) {
                        const int ix = ox * stride + kx - left;
                        if (ix >= 0 && ix < w)
                            row[oy * ow + ox] = plane[iy * w + ix];
                    }
                }
            }
        }
    }

    cv::Mat result;
    cv::gemm(conv.weight, columns, 1.0, cv::Mat(), 0.0, result);
    for (int o = 0; o < conv.out; ++o) {
        cv::Mat row = result.row(o);
        row += cv::Scalar(conv.bias.at<float>(o, 0));
    }
    *outH = oh;
    *outW = ow;
    return result;
}

std::optional<QVector<int>> PaliGemmaMaskEncoder::encode(const cv::Mat &mask01) const
{
    if (!isLoaded() || mask01.rows != 64 || mask01.cols != 64 || mask01.type() != CV_32F)
        return std::nullopt;

    // [-1, 1], one channel, flattened row-major.
    cv::Mat x = mask01.clone().reshape(1, 1);
    x = (x - 0.5) * 2.0;
    int h = 64, w = 64;

    const auto relu = [](cv::Mat &m) { cv::max(m, 0.0, m); };

    for (const Conv &conv : m_down) {
        x = convSame(x, h, w, conv, 2, &h, &w);
        relu(x);
    }
    for (const auto &block : m_res) {
        const cv::Mat skip = x.clone();
        x = convSame(x, h, w, block[0], 1, &h, &w);
        relu(x);
        x = convSame(x, h, w, block[1], 1, &h, &w);
        relu(x);
        x = convSame(x, h, w, block[2], 1, &h, &w);
        x += skip;
    }
    x = convSame(x, h, w, m_last, 1, &h, &w);
    if (h * w != 16)
        return std::nullopt;

    // Nearest codebook row per grid cell. |z|^2 is the same for every row of a
    // cell, so only -2 z.e + |e|^2 decides the argmin.
    const cv::Mat cells = x.t();   // [16, D]
    cv::Mat dots;
    cv::gemm(cells, m_codebook, 1.0, cv::Mat(), 0.0, dots, cv::GEMM_2_T);   // [16, K]
    cv::Mat norms;
    cv::reduce(m_codebook.mul(m_codebook), norms, 1, cv::REDUCE_SUM);        // [K, 1]

    QVector<int> codes;
    codes.reserve(16);
    for (int i = 0; i < 16; ++i) {
        int best = 0;
        double bestDistance = std::numeric_limits<double>::max();
        for (int k = 0; k < m_codebook.rows; ++k) {
            const double distance = double(norms.at<float>(k, 0)) - 2.0 * double(dots.at<float>(i, k));
            if (distance < bestDistance) {
                bestDistance = distance;
                best = k;
            }
        }
        codes.append(best);
    }
    return codes;
}

std::optional<QVector<int>> PaliGemmaMaskEncoder::encode(const QImage &mask64) const
{
    if (mask64.size() != QSize(64, 64))
        return std::nullopt;
    const QImage gray = mask64.convertToFormat(QImage::Format_Grayscale8);
    cv::Mat mask(64, 64, CV_32F);
    for (int y = 0; y < 64; ++y) {
        const uchar *line = gray.constScanLine(y);
        float *out = mask.ptr<float>(y);
        for (int x = 0; x < 64; ++x)
            out[x] = line[x] / 255.0f;
    }
    return encode(mask);
}
