#ifndef PALIGEMMAMASKENCODER_H
#define PALIGEMMAMASKENCODER_H

#include <QImage>
#include <QString>
#include <QVector>

#include <opencv2/core.hpp>

#include <optional>

// PaliGemma's segmentation-mask encoder: turns one object's mask into the 16
// codes (0-127) that PaliGemma writes as <seg000>..<seg127> tokens.
//
// A port of big_vision's VQ-VAE encoder (pp/proj/paligemma/segmentation.py):
// four stride-2 convolutions with ReLU, two residual blocks, a final
// convolution, then the nearest codebook entry for each cell of the 4x4 grid,
// row-major. Convolutions use TensorFlow's "SAME" padding, which is
// asymmetric for stride 2. It is small enough to run as plain matrix
// multiplies on the CPU, so no inference runtime is needed.
//
// Weights come from Google's vae-oid.npz, converted once with
// tools/paligemma_mask_encoder.py into a .pgvq file.
class PaliGemmaMaskEncoder
{
public:
    bool load(const QString &path, QString *error);
    bool isLoaded() const { return !m_codebook.empty(); }

    // `mask01`: 64x64 CV_32F in [0, 1], the object's mask cropped to its box
    // and resized (antialiased, not thresholded) as PaliGemma's data was.
    std::optional<QVector<int>> encode(const cv::Mat &mask01) const;

    // The same from a 64x64 8-bit grayscale image, 0-255.
    std::optional<QVector<int>> encode(const QImage &mask64) const;

private:
    struct Conv
    {
        cv::Mat weight;   // [out, in*kh*kw], from PyTorch OIHW
        cv::Mat bias;     // [out, 1]
        int out = 0;
        int in = 0;
        int kh = 0;
        int kw = 0;
    };

    // x: [channels, h*w]; returns [out, oh*ow].
    static cv::Mat convSame(const cv::Mat &x, int h, int w, const Conv &conv, int stride,
                            int *outH, int *outW);

    Conv m_down[4];
    Conv m_res[2][3];
    Conv m_last;
    cv::Mat m_codebook;   // [K, D]
};

#endif // PALIGEMMAMASKENCODER_H
