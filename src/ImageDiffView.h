#pragma once

#include <QImage>
#include <QWidget>

#include <memory>

class QSvgRenderer;

// One version of an image file: decoded raster, or an SVG kept as a renderer so it stays sharp.
struct ImageVersion
{
    bool present = false;      // the file exists in this version
    qint64 bytes = 0;
    QImage raster;
    std::shared_ptr<QSvgRenderer> svg;
    QSize size() const;
    bool valid() const;

    static ImageVersion decode(const QByteArray &data, const QString &path);
};

// Shows the before/after versions of an image side by side (one pane for added or deleted files),
// scaled to fit, over a checkerboard so transparency is visible.
class ImageDiffView : public QWidget
{
    Q_OBJECT
public:
    explicit ImageDiffView(QWidget *parent = nullptr);
    void setImages(const ImageVersion &before, const ImageVersion &after);
    void clear();

    static bool isImagePath(const QString &path);

protected:
    void paintEvent(QPaintEvent *e) override;

private:
    void paintPane(QPainter &p, const QRect &r, const ImageVersion &v, const QString &title, const QColor &accent) const;

    ImageVersion m_before, m_after;
};
