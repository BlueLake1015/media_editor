#include "Icons.h"

#include "Theme.h"

#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

// All drawings are made for a square of 24 x 24
void drawIcon(QPainter &p, Icon which, const QRectF &where, const QColor &colour)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(where.topLeft());
    p.scale(where.width() / 24, where.height() / 24);
    p.setPen(QPen(colour, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    const auto line = [&](double x1, double y1, double x2, double y2) { p.drawLine(QPointF(x1, y1), QPointF(x2, y2)); };
    const auto filled = [&] { p.setPen(Qt::NoPen), p.setBrush(colour); };
    switch (which) {
    case Icon::Add:
        line(12, 5, 12, 19);
        line(5, 12, 19, 12);
        break;
    case Icon::Disc:
        p.drawEllipse(QPointF(12, 12), 8.5, 8.5);
        p.drawEllipse(QPointF(12, 12), 2.5, 2.5);
        break;
    case Icon::Remove:
        line(6.5, 6.5, 17.5, 17.5);
        line(17.5, 6.5, 6.5, 17.5);
        break;
    case Icon::Up:
        p.drawPolyline(QPolygonF{{6, 14.5}, {12, 8.5}, {18, 14.5}});
        break;
    case Icon::Down:
        p.drawPolyline(QPolygonF{{6, 9.5}, {12, 15.5}, {18, 9.5}});
        break;
    case Icon::Folder:
        p.drawPolygon(QPolygonF{{3.5, 6}, {9.5, 6}, {11.5, 8.5}, {20.5, 8.5}, {20.5, 18.5}, {3.5, 18.5}});
        break;
    case Icon::Start:
        filled();
        p.drawPolygon(QPolygonF{{7, 4.5}, {19.5, 12}, {7, 19.5}});
        break;
    case Icon::Pause:
        filled();
        p.drawRoundedRect(QRectF(6, 5, 4, 14), 1, 1);
        p.drawRoundedRect(QRectF(14, 5, 4, 14), 1, 1);
        break;
    case Icon::Stop:
        filled();
        p.drawRoundedRect(QRectF(6, 6, 12, 12), 1.5, 1.5);
        break;
    case Icon::Record:
        p.drawEllipse(QPointF(12, 12), 8.5, 8.5);
        p.setBrush(colour);
        p.drawEllipse(QPointF(12, 12), 4, 4);
        break;
    case Icon::Film:
        p.drawRoundedRect(QRectF(3.5, 5.5, 17, 13), 1.5, 1.5);
        line(7.5, 5.5, 7.5, 18.5);
        line(16.5, 5.5, 16.5, 18.5);
        for (const double y : {9.8, 14.2}) {
            line(3.5, y, 7.5, y);
            line(16.5, y, 20.5, y);
        }
        break;
    case Icon::Note:
        p.drawPolyline(QPolygonF{{9, 17}, {9, 5.5}, {18, 4}, {18, 15.5}});
        p.setBrush(colour);
        p.drawEllipse(QPointF(6.8, 17.2), 2.2, 1.8);
        p.drawEllipse(QPointF(15.8, 15.7), 2.2, 1.8);
        break;
    }
    p.restore();
}

QIcon icon(Icon which)
{
    QIcon out;
    for (const auto &[mode, colour] : {std::pair(QIcon::Normal, Theme::text), std::pair(QIcon::Disabled, QColor(0x5a, 0x5f, 0x68))})
        for (const int size : {16, 32, 48}) {
            QPixmap pixmap(size, size);
            pixmap.fill(Qt::transparent);
            QPainter p(&pixmap);
            drawIcon(p, which, QRectF(0, 0, size, size), colour);
            p.end();
            out.addPixmap(pixmap, mode);
        }
    return out;
}

// A frame with crop marks and an arrow: edit and convert
void drawLogo(QPainter &p, const QRectF &where)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(where.topLeft());
    p.scale(where.width() / 64, where.height() / 64);
    QLinearGradient back(0, 0, 0, 64);
    back.setColorAt(0, QColor(0x33, 0x37, 0x3f));
    back.setColorAt(1, QColor(0x15, 0x17, 0x1a));
    p.setPen(Qt::NoPen);
    p.setBrush(back);
    p.drawRoundedRect(QRectF(2, 2, 60, 60), 13, 13);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(0xe8, 0xea, 0xed), 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolyline(QPolygonF{{18, 10}, {18, 46}, {54, 46}});
    p.drawPolyline(QPolygonF{{10, 18}, {46, 18}, {46, 54}});
    QLinearGradient gold(0, 24, 0, 40);
    gold.setColorAt(0, QColor(0xff, 0xcd, 0x5e));
    gold.setColorAt(1, QColor(0xe0, 0x86, 0x12));
    p.setPen(Qt::NoPen);
    p.setBrush(gold);
    p.drawPolygon(QPolygonF{{26, 24}, {40, 32}, {26, 40}});
    p.restore();
}

QIcon appIcon()
{
    QIcon out;
    for (const int size : {16, 24, 32, 48, 64, 128, 256}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        drawLogo(p, QRectF(0, 0, size, size));
        p.end();
        out.addPixmap(pixmap);
    }
    return out;
}
