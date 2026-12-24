#include "ui/Icons.h"

#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

namespace {

constexpr int S = 64; // drawing canvas, scaled down by QIcon

void arrowHead(QPainter &p, QPointF tip, qreal angleDeg, qreal size)
{
    p.save();
    p.translate(tip);
    p.rotate(angleDeg);
    QPainterPath a;
    a.moveTo(0, 0);
    a.lineTo(-size, -size * 0.75);
    a.moveTo(0, 0);
    a.lineTo(-size, size * 0.75);
    p.drawPath(a);
    p.restore();
}

void paint(QPainter &p, Icons::Kind k)
{
    switch (k) {
    case Icons::Repo: {
        QPainterPath b;
        b.addRoundedRect(QRectF(14, 8, 36, 48), 5, 5);
        p.drawPath(b);
        p.drawLine(QPointF(22, 8), QPointF(22, 56));
        p.drawLine(QPointF(29, 20), QPointF(42, 20));
        p.drawLine(QPointF(29, 30), QPointF(42, 30));
        break;
    }
    case Icons::Branch: {
        p.drawEllipse(QPointF(20, 14), 6, 6);
        p.drawEllipse(QPointF(20, 50), 6, 6);
        p.drawEllipse(QPointF(44, 20), 6, 6);
        p.drawLine(QPointF(20, 20), QPointF(20, 44));
        QPainterPath c;
        c.moveTo(44, 26);
        c.cubicTo(44, 38, 20, 34, 20, 44);
        p.drawPath(c);
        break;
    }
    case Icons::Fetch:
    case Icons::Refresh: {
        QRectF r(14, 14, 36, 36);
        p.drawArc(r, 30 * 16, 150 * 16);
        p.drawArc(r, 210 * 16, 150 * 16);
        arrowHead(p, QPointF(16.4, 23), 110, 8);
        arrowHead(p, QPointF(47.6, 41), -70, 8);
        break;
    }
    case Icons::Push:
    case Icons::Publish:
        p.drawLine(QPointF(32, 46), QPointF(32, 12));
        arrowHead(p, QPointF(32, 12), -90, 12);
        p.drawLine(QPointF(16, 54), QPointF(48, 54));
        break;
    case Icons::Pull:
        p.drawLine(QPointF(32, 10), QPointF(32, 44));
        arrowHead(p, QPointF(32, 44), 90, 12);
        p.drawLine(QPointF(16, 54), QPointF(48, 54));
        break;
    case Icons::Plus:
        p.drawLine(QPointF(32, 14), QPointF(32, 50));
        p.drawLine(QPointF(14, 32), QPointF(50, 32));
        break;
    case Icons::Folder: {
        QPainterPath f;
        f.moveTo(10, 18);
        f.lineTo(26, 18);
        f.lineTo(31, 24);
        f.lineTo(54, 24);
        f.lineTo(54, 50);
        f.lineTo(10, 50);
        f.closeSubpath();
        p.drawPath(f);
        break;
    }
    case Icons::Clone:
        p.drawLine(QPointF(32, 8), QPointF(32, 38));
        arrowHead(p, QPointF(32, 38), 90, 11);
        p.drawPolyline(QPolygonF({QPointF(12, 36), QPointF(12, 54), QPointF(52, 54), QPointF(52, 36)}));
        break;
    case Icons::Check:
        p.drawPolyline(QPolygonF({QPointF(14, 34), QPointF(27, 46), QPointF(50, 20)}));
        break;
    case Icons::Remote:
        p.drawEllipse(QPointF(32, 32), 20, 20);
        p.drawEllipse(QRectF(24, 12, 16, 40));
        p.drawLine(QPointF(12, 32), QPointF(52, 32));
        break;
    case Icons::Trash:
        p.drawLine(QPointF(12, 18), QPointF(52, 18));
        p.drawPolyline(QPolygonF({QPointF(25, 18), QPointF(25, 10), QPointF(39, 10), QPointF(39, 18)}));
        p.drawPolyline(QPolygonF({QPointF(17, 18), QPointF(20, 55), QPointF(44, 55), QPointF(47, 18)}));
        p.drawLine(QPointF(27, 28), QPointF(28, 45));
        p.drawLine(QPointF(37, 28), QPointF(36, 45));
        break;
    }
}

} // namespace

namespace Icons {

QIcon get(Kind kind, const QColor &color)
{
    static QHash<QString, QIcon> cache;
    const QString key = QString::number(kind) + color.name(QColor::HexArgb);
    if (auto it = cache.constFind(key); it != cache.constEnd())
        return *it;
    QPixmap pm(S, S);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(color, 5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    paint(p, kind);
    p.end();
    QIcon icon(pm);
    cache.insert(key, icon);
    return icon;
}

QIcon status(QChar glyph, const QColor &color)
{
    static QHash<QString, QIcon> cache;
    const QString key = QString(glyph) + color.name(QColor::HexArgb);
    if (auto it = cache.constFind(key); it != cache.constEnd())
        return *it;
    QPixmap pm(S, S);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    QColor fill = color;
    fill.setAlpha(40);
    p.setPen(QPen(color, 4));
    p.setBrush(fill);
    p.drawRoundedRect(QRectF(6, 6, 52, 52), 12, 12);
    QFont f;
    f.setBold(true);
    f.setPixelSize(38);
    p.setFont(f);
    p.drawText(QRectF(0, -2, S, S), Qt::AlignCenter, QString(glyph));
    p.end();
    QIcon icon(pm);
    cache.insert(key, icon);
    return icon;
}

} // namespace Icons
