#ifndef ANNOTATIONGRAPHICSVIEW_H
#define ANNOTATIONGRAPHICSVIEW_H

#include <QGraphicsView>

#include "../core/prediction.h"
#include "../core/annoshape.h"
#include "../core/appsettings.h"
#include "../core/labelschema.h"

#include <QImage>
#include <QSet>

class QGraphicsItem;
class QGraphicsPixmapItem;
class QGraphicsPathItem;
class RectShapeItem;
class MultiPointShapeItem;

class AnnotationGraphicsView : public QGraphicsView
{
    Q_OBJECT
public:
    enum class DrawMode {
        None,
        Rect,
        Square,
        Polygon,
        Polyline,
        Keypoint,
        Skeleton,

        // Click-to-segment. Unlike the others this mode does not produce a shape
        // directly: it accumulates a prompt, something else turns that into a
        // mask, and the result is committed explicitly.
        Sam,

        // Painting. A stroke or a picked region is reported, and the window makes of it
        // what the selection says: more or less of the selected outline, or a new one.
        Ellipse,
        Brush,
        Eraser,
        Wand
    };

    explicit AnnotationGraphicsView(QWidget *parent = nullptr);
    ~AnnotationGraphicsView() override;

    void setImage(const QImage &image);
    void setShapes(const QVector<AnnoShape> &shapes, const LabelSchema &schema);

    // Model output, drawn dashed and translucent underneath the real shapes and
    // deliberately not editable. A prediction is a proposal, so it must be
    // visibly different from an annotation and must not be draggable — dragging
    // one would imply an edit that has nowhere to be stored.
    void setPredictions(const QVector<Prediction> &predictions, const LabelSchema &schema);
    void clearPredictions();

    // Draws one prediction emphasised, following the panel's selection.
    void setHighlightedPrediction(const QString &predictionId);

    // ---- SAM prompting ------------------------------------------------------

    // The live mask for the current prompt. Empty hides the preview.
    void setSamPreview(const QVector<QPointF> &polygon);

    // Drops the accumulated prompt and the preview without emitting anything.
    void clearSamPrompt();
    bool hasSamPrompt() const;

    // Scales the image to fill the viewport and re-enables auto-fit, so later
    // window resizes keep it fitted.
    void fitImageInView();

    // Zooming is an explicit choice, so it turns auto-fit off and the chosen
    // scale survives a resize. Anchored at the middle of the view.
    void zoomBy(double factor);

    // One image pixel per screen pixel, keeping the same point in the middle.
    void zoomToActualSize();

    // Current scale: 1.0 is 100%.
    double zoomFactor() const;

    // What the plain wheel does; Ctrl+wheel always zooms.
    void setWheelAction(AppSettings::WheelAction action) { m_wheelAction = action; }

    // Keep new and edited shapes inside the image.
    void setClampToImage(bool clamp);

    // ---- display adjustments (U12) --------------------------------------------

    // Brightness and contrast in -1..1 (0 = as is), gamma 0.2..3 (1 = as is).
    // Display only: the pixel readout and every model still see the real image.
    void setImageAdjustment(double brightness, double contrast, double gamma);
    QImage displayedImage() const;

    // Shape fill opacity in percent.
    void setFillOpacity(int percent);

    // Each shape (each track) in its own colour rather than its class colour.
    void setColorByInstance(bool on);

    // Full-width and full-height lines through the pointer.
    void setCrosshairVisible(bool visible);

    void setDrawMode(DrawMode mode);
    bool isPainting() const
    {
        return m_drawMode == DrawMode::Brush || m_drawMode == DrawMode::Eraser || m_drawMode == DrawMode::Wand;
    }

    // In pixels of the image.
    double brushRadius() const { return m_brushRadius; }
    void setBrushRadius(double radius);
    DrawMode drawMode() const { return m_drawMode; }

    // Label whose keypoint template new skeletons are placed from, so a skeleton
    // starts with the right number of named points for its class.
    void setActiveLabelId(int labelId) { m_activeLabelId = labelId; }

    void setShowPointNames(bool show);
    bool showPointNames() const { return m_showPointNames; }

    // ---- what the canvas draws ----------------------------------------------
    //
    // Both are re-applied by setShapes(), so the choice survives a frame change
    // rather than resetting every time the playhead moves.

    // Class captions on annotation shapes.
    void setShowShapeLabels(bool show);
    bool showShapeLabels() const { return m_showShapeLabels; }

    // Annotation shapes themselves. Hidden items receive no mouse events, so
    // this also suppresses selecting and dragging what cannot be seen.
    void setShapesVisible(bool visible);
    bool shapesVisible() const { return m_shapesVisible; }

    int selectedShapeIndex() const;
    void selectShape(int shapeIndex);

    // Shapes the canvas should not draw (hidden in the shapes table, or of a
    // hidden class). Hidden shapes cannot be clicked either.
    void setHiddenShapeIndices(const QSet<int> &shapeIndices);
    bool isShapeShown(int shapeIndex) const { return m_shapesVisible && !m_hiddenShapeIndices.contains(shapeIndex); }

    // Every selected shape, ascending.
    QVector<int> selectedShapeIndices() const;
    void selectShapes(const QVector<int> &shapeIndices);
    void selectAllShapes();

    // Removes the vertex last clicked on the selected polygon, if there is one
    // that can go. Delete tries this before deleting whole shapes.
    bool removeActiveVertex();

    // Delete: the active vertex if any, else every selected shape (as
    // deleteRequested). Returns whether anything was asked for.
    bool deleteSelection();

signals:
    void rectDrawn(const QRectF &imageRect);
    void multiPointShapeDrawn(ShapeType type, const QVector<QPointF> &points);
    void shapeGeometryChanged(int shapeIndex, const QRectF &imageRect);
    void shapeRotationChanged(int shapeIndex, double degrees);
    void multiPointShapeGeometryChanged(int shapeIndex, const QVector<QPointF> &points);
    void shapeVisibilityChanged(int shapeIndex, const QVector<int> &visibility);
    // The canvas selection changed (click, rubber band, Ctrl+A ...).
    void selectionChanged(const QVector<int> &shapeIndices);

    // A stroke of the brush in image pixels; `erase` for the eraser, or for the brush with
    // the right button or Alt.
    void strokePainted(const QVector<QPointF> &path, double radius, bool erase);
    // What the magic wand took: the region that looks like the point that was clicked.
    void regionPicked(const QVector<QVector<QPointF>> &rings, bool takeAway, const QPointF &at);
    void brushRadiusChanged(double radius);

    // Delete pressed with these shapes selected, ascending.
    void deleteRequested(const QVector<int> &shapeIndices);

    // The SAM prompt changed and a new mask should be computed. Coordinates are
    // in image pixels.
    void samPromptChanged(const QVector<QPointF> &positivePoints,
                          const QVector<QPointF> &negativePoints, const QRectF &box);

    // The user accepted the previewed mask (Enter, or double-click).
    void samCommitRequested();

    // The user abandoned the prompt (Escape).
    void samCancelled();

    // ---- navigation feedback ------------------------------------------------
    void zoomChanged(double factor);

    // The pointer's position in image pixels, and the colour of the pixel under
    // it when it is inside the image.
    void cursorMoved(const QPointF &imagePos, bool insideImage, const QColor &pixel);
    void cursorLeftCanvas();

    // Wheel set to step frames: -1 for the previous frame, +1 for the next.
    void frameStepRequested(int delta);

    // Escape with nothing in progress (no shape being drawn, no SAM prompt):
    // the selection is cleared and the window goes back to the Select tool.
    void escapePressed();

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void drawForeground(QPainter *painter, const QRectF &rect) override;

private:
    // Scales by `factor` (clamped to kMinZoom..kMaxZoom overall) keeping the
    // scene point under `viewportPos` where it is.
    void zoomAround(double factor, const QPointF &viewportPos);
    void restoreModeCursor();
    void reportCursor(const QPoint &viewportPos);
    void applyImageAdjustment();
    void updateCrosshairStrips(const QPoint &previous, const QPoint &current);
    QColor colorFor(const AnnoShape &shape, const LabelSchema &schema) const;

    // The rectangle shapes are kept inside: the image, or nothing when clamping
    // is off.
    QRectF editBounds() const;
    QPointF clampToImage(const QPointF &scenePos) const;



    QRectF rubberBandRect(const QPointF &start, const QPointF &current) const;
    void updatePendingPathItem(const QPointF &cursorPos);
    void finishPendingShape();
    void cancelPendingShape();
    void clearShapeItems();

    // Pushes m_showShapeLabels / m_shapesVisible onto the current items.
    void applyDisplayOptions();

    // Caption for a shape: the class name, plus the track id when the shape
    // comes from one, so a tracked object is identifiable frame to frame.
    QString labelTextForShape(const AnnoShape &shape, const LabelSchema &schema) const;
    void clearPredictionItems();
    void rebuildPredictionItems();

    // ---- painting -----------------------------------------------------------
    bool handlePaintPress(QMouseEvent *event);
    void movePaint(const QPoint &viewportPos);
    bool finishPaint();
    void cancelPaint();
    void showPaint();
    void pickRegion(int tolerance);
    void placeBrushCursor(const QPoint &viewportPos);
    void hideBrushCursor();

    // ---- SAM prompting ------------------------------------------------------
    bool handleSamPress(QMouseEvent *event);
    bool handleSamRelease(QMouseEvent *event);
    void rebuildSamItems();
    void clearSamItems();
    void emitSamPrompt();

    QGraphicsScene *m_scene;
    QGraphicsPixmapItem *m_imageItem;

    // Kept beside the pixmap for reading pixel values under the cursor; QImage
    // is implicitly shared, so this costs no copy.
    QImage m_image;

    // ---- navigation ---------------------------------------------------------
    AppSettings::WheelAction m_wheelAction = AppSettings::WheelAction::Zoom;
    bool m_spaceHeld = false;
    bool m_panning = false;
    QPoint m_panLast;
    int m_wheelStepRemainder = 0;   // angle delta not yet turned into a frame step
    static constexpr double kMinZoom = 0.02;
    static constexpr double kMaxZoom = 64.0;
    QVector<RectShapeItem *> m_rectShapeItems;
    QVector<MultiPointShapeItem *> m_multiPointShapeItems;

    // Predictions are plain path/text items rather than shape items: they carry
    // no handles, no drag behaviour and no index into the annotation list.
    QVector<QGraphicsItem *> m_predictionItems;
    QVector<Prediction> m_predictions;
    QString m_highlightedPredictionId;

    // ---- SAM prompting ------------------------------------------------------
    QVector<QPointF> m_samPositive;
    QVector<QPointF> m_samNegative;
    QRectF m_samBox;
    QVector<QPointF> m_samPreview;
    QVector<QGraphicsItem *> m_samItems;

    // A press only becomes a point on release, and only if the mouse barely
    // moved: the same gesture starts a box drag, and deciding at press time
    // would make every box also drop a stray point.
    QPointF m_samPressPos;
    bool m_samPressWasNegative = false;
    bool m_samDragging = false;

    // ---- painting -----------------------------------------------------------
    double m_brushRadius = 12.0;
    QVector<QPointF> m_paintPath;                  // of the stroke in progress
    QVector<QVector<QPointF>> m_pickedRegion;      // of the wand
    QPoint m_paintPressPos;
    bool m_paintErases = false;
    QGraphicsPathItem *m_paintItem = nullptr;      // the stroke, region or ellipse so far
    QGraphicsEllipseItem *m_brushCursor = nullptr;
    static constexpr int kWandTolerance = 24;

    DrawMode m_drawMode = DrawMode::None;
    QGraphicsRectItem *m_rubberBand = nullptr;
    QPointF m_rubberBandStart;

    QVector<QPointF> m_pendingPoints;
    QGraphicsPathItem *m_pendingPathItem = nullptr;
    // Ring on a polygon's first point: clicking it closes the polygon.
    QGraphicsEllipseItem *m_pendingStartMarker = nullptr;
    bool m_clampToImage = true;

    // Copy of the schema from the last setShapes(), needed when a new skeleton is
    // placed and its template has to be resolved from the active label.
    LabelSchema m_schema;
    int m_activeLabelId = -1;
    bool m_showPointNames = false;
    bool m_showShapeLabels = true;
    bool m_shapesVisible = true;
    QSet<int> m_hiddenShapeIndices;

    // ---- display adjustments --------------------------------------------------
    double m_brightness = 0.0;
    double m_contrast = 0.0;
    double m_gamma = 1.0;
    QImage m_displayedImage;
    int m_fillAlpha = 51;
    bool m_colorByInstance = false;
    QVector<AnnoShape> m_lastShapes;   // for recolouring without a new frame
    bool m_crosshair = false;
    bool m_cursorInViewport = false;
    QPoint m_cursorViewportPos;

    // While set, the image is refitted on every resize. The first fit happens
    // during construction when the viewport is still tiny, so without this the
    // image stays at that initial scale once the window opens for real.
    bool m_autoFit = true;
};

#endif // ANNOTATIONGRAPHICSVIEW_H
