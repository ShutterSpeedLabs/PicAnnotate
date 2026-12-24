#include "edgepath.h"

#include "../trackers/cvimageconvert.h"

#include <opencv2/imgproc.hpp>
#include <opencv2/imgproc/segmentation.hpp>

#include <algorithm>
#include <cmath>

struct EdgePath::Tool
{
    cv::segmentation::IntelligentScissorsMB scissors;
};

EdgePath::EdgePath() = default;
EdgePath::~EdgePath() = default;

void EdgePath::setImage(const QImage &image)
{
    m_image = image;
    m_begun = false;
}

bool EdgePath::begin(const QPointF &from)
{
    m_begun = false;
    const QPoint start(int(std::floor(from.x())), int(std::floor(from.y())));
    if (!m_image.rect().contains(start))
        return false;
    m_area = QRect(start.x() - kReach, start.y() - kReach, 2 * kReach, 2 * kReach).intersected(m_image.rect());
    if (m_area.width() < 8 || m_area.height() < 8)
        return false;
    try {
        m_tool = std::make_unique<Tool>();
        m_tool->scissors.setEdgeFeatureCannyParameters(32, 100).setGradientMagnitudeMaxLimit(200);
        m_tool->scissors.applyImage(qImageToBgrMat(m_image.copy(m_area)));
        const QPoint inside = start - m_area.topLeft();
        m_tool->scissors.buildMap(cv::Point(inside.x(), inside.y()));
    } catch (const cv::Exception &) {
        m_tool.reset();
        return false;
    }
    m_from = from;
    m_begun = true;
    return true;
}

QVector<QPointF> EdgePath::to(const QPointF &point) const
{
    if (!m_begun || !m_tool)
        return {m_from, point};
    const QPoint target(std::clamp(int(std::floor(point.x())), m_area.left(), m_area.right()),
                        std::clamp(int(std::floor(point.y())), m_area.top(), m_area.bottom()));
    std::vector<cv::Point> contour;
    try {
        m_tool->scissors.getContour(cv::Point(target.x() - m_area.left(), target.y() - m_area.top()), contour);
    } catch (const cv::Exception &) {
        return {m_from, point};
    }
    std::vector<cv::Point> few;
    if (contour.size() > 2)
        cv::approxPolyDP(contour, few, 0.9, false);
    else
        few = contour;
    QVector<QPointF> way{m_from};
    for (size_t i = 1; i + 1 < few.size(); ++i)
        way.append(QPointF(few[i].x + m_area.left() + 0.5, few[i].y + m_area.top() + 0.5));
    way.append(point);
    return way;
}
