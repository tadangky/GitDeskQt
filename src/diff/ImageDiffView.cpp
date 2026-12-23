#include "diff/ImageDiffView.h"

#include "ui/Theme.h"

#include <QBuffer>
#include <QFileInfo>
#include <QImageReader>
#include <QLocale>
#include <QPainter>
#include <QSvgRenderer>

namespace {

bool isSvgPath(const QString &path)
{
    const QString s = QFileInfo(path).suffix().toLower();
    return s == QLatin1String("svg") || s == QLatin1String("svgz");
}

QColor pick(const QColor &c, const QColor &fallback)
{
    return c.isValid() ? c : fallback;
}

} // namespace

QSize ImageVersion::size() const
{
    if (svg)
        return svg->defaultSize();
    return raster.size();
}

bool ImageVersion::valid() const
{
    return svg ? svg->isValid() : !raster.isNull();
}

ImageVersion ImageVersion::decode(const QByteArray &data, const QString &path)
{
    ImageVersion v;
    v.present = true;
    v.bytes = data.size();
    if (isSvgPath(path)) {
        // QSvgRenderer handles SVG Tiny 1.2 without scripts or external resources.
        auto r = std::make_shared<QSvgRenderer>();
        if (r->load(data) && r->isValid())
            v.svg = r;
        return v;
    }
    QBuffer buf;
    buf.setData(data);
    buf.open(QIODevice::ReadOnly);
    QImageReader reader(&buf);
    reader.setAutoTransform(true);
    reader.setAllocationLimit(512); // MB: refuse decompression bombs
    v.raster = reader.read();
    return v;
}

bool ImageDiffView::isImagePath(const QString &path)
{
    static const QStringList exts{QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
                                  QStringLiteral("gif"), QStringLiteral("bmp"), QStringLiteral("ico"),
                                  QStringLiteral("webp"), QStringLiteral("svg"), QStringLiteral("svgz"),
                                  QStringLiteral("tif"), QStringLiteral("tiff"), QStringLiteral("tga"),
                                  QStringLiteral("pbm"), QStringLiteral("pgm"), QStringLiteral("ppm")};
    return exts.contains(QFileInfo(path).suffix().toLower());
}

ImageDiffView::ImageDiffView(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
}

void ImageDiffView::setImages(const ImageVersion &before, const ImageVersion &after)
{
    m_before = before;
    m_after = after;
    update();
}

void ImageDiffView::clear()
{
    m_before = {};
    m_after = {};
    update();
}

void ImageDiffView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const ThemeColors &c = Theme::colors();
    p.fillRect(rect(), pick(c.window, palette().color(QPalette::Base)));
    const QColor removed = pick(c.danger, QColor(248, 81, 73));
    const QColor added = pick(c.success, QColor(46, 160, 67));

    const QRect area = rect().adjusted(16, 16, -16, -16);
    if (m_before.present && m_after.present) {
        const int half = (area.width() - 16) / 2;
        paintPane(p, QRect(area.left(), area.top(), half, area.height()), m_before, tr("Before"), removed);
        paintPane(p, QRect(area.right() - half + 1, area.top(), half, area.height()), m_after, tr("After"), added);
    } else if (m_after.present) {
        paintPane(p, area, m_after, tr("Added"), added);
    } else if (m_before.present) {
        paintPane(p, area, m_before, tr("Deleted"), removed);
    }
}

void ImageDiffView::paintPane(QPainter &p, const QRect &r, const ImageVersion &v, const QString &title,
                              const QColor &accent) const
{
    const ThemeColors &c = Theme::colors();
    const QColor muted = pick(c.muted, QColor(Qt::gray));
    const QColor border = pick(c.border, QColor(Qt::gray));

    // Caption: coloured title, then size and dimensions.
    QFont bold = font();
    bold.setBold(true);
    const QFontMetrics fm(bold);
    const int capH = fm.height() + 10;
    p.setFont(bold);
    p.setPen(accent);
    p.drawText(QRect(r.left(), r.top(), r.width(), capH), Qt::AlignLeft | Qt::AlignVCenter, title);
    QString info = QLocale().formattedDataSize(v.bytes);
    if (v.valid()) {
        const QSize s = v.size();
        info = QStringLiteral("%1 × %2 px   ·   %3").arg(s.width()).arg(s.height()).arg(info);
        if (v.svg)
            info += QStringLiteral("   ·   SVG");
    }
    p.setFont(font());
    p.setPen(muted);
    p.drawText(QRect(r.left() + fm.horizontalAdvance(title) + 12, r.top(), r.width(), capH),
               Qt::AlignLeft | Qt::AlignVCenter, info);

    const QRect box(r.left(), r.top() + capH, r.width(), r.height() - capH);
    p.setPen(QPen(border, 1));
    p.setBrush(Qt::NoBrush);
    p.drawRect(box.adjusted(0, 0, -1, -1));
    p.fillRect(QRect(box.left(), box.top(), box.width(), 2), accent);

    if (!v.valid()) {
        p.setPen(muted);
        p.drawText(box, Qt::AlignCenter, tr("This image cannot be displayed"));
        return;
    }

    // Fit inside the box; raster images are not enlarged beyond 4x (tiny icons) or blurred upward otherwise.
    const QRect inner = box.adjusted(12, 12, -12, -12);
    const QSize src = v.size().isEmpty() ? QSize(256, 256) : v.size();
    double scale = qMin(double(inner.width()) / src.width(), double(inner.height()) / src.height());
    if (!v.svg)
        scale = qMin(scale, src.width() <= 64 && src.height() <= 64 ? 4.0 : 1.0);
    const QSize dst(qMax(1, int(src.width() * scale)), qMax(1, int(src.height() * scale)));
    const QRect target(inner.left() + (inner.width() - dst.width()) / 2, inner.top() + (inner.height() - dst.height()) / 2,
                       dst.width(), dst.height());

    // Checkerboard behind the image shows transparent areas.
    const int cell = 8;
    const QColor light = c.dark ? QColor(58, 62, 70) : QColor(255, 255, 255);
    const QColor dark = c.dark ? QColor(44, 47, 54) : QColor(228, 230, 234);
    p.save();
    p.setClipRect(target);
    p.fillRect(target, light);
    for (int y = target.top(); y < target.bottom(); y += cell)
        for (int x = target.left() + (((y - target.top()) / cell) % 2) * cell; x < target.right(); x += 2 * cell)
            p.fillRect(QRect(x, y, cell, cell), dark);
    p.restore();

    if (v.svg) {
        v.svg->render(&p, QRectF(target));
    } else {
        p.setRenderHint(QPainter::SmoothPixmapTransform, scale < 1.0);
        p.drawImage(target, v.raster);
    }
    p.setPen(QPen(border, 1));
    p.drawRect(target.adjusted(-1, -1, 0, 0));
}
