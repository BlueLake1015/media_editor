// make_icons <directory>: writes xvmediaeditor.png, xvmediaeditor.ico and the arrows of the style sheet.
#include "Icons.h"

#include <QBuffer>
#include <QDataStream>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>

static QByteArray png(int size)
{
    QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    drawLogo(p, QRectF(0, 0, size, size));
    p.end();
    QByteArray data;
    QBuffer buffer(&data);
    image.save(&buffer, "PNG");
    return data;
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    if (argc != 2)
        return 1;
    const QString dir = QString::fromLocal8Bit(argv[1]);
    QFile out(dir + QStringLiteral("/xvmediaeditor.png"));
    if (!out.open(QIODevice::WriteOnly))
        return 1;
    out.write(png(256));

    for (const bool down : {true, false}) {
        QImage arrow(16, 16, QImage::Format_ARGB32_Premultiplied);
        arrow.fill(Qt::transparent);
        QPainter p(&arrow);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(0xb4, 0xb9, 0xc2), 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const qreal tip = down ? 10.5 : 5.5, base = down ? 5.5 : 10.5;
        p.drawPolyline(QPolygonF{QPointF(3.5, base), QPointF(8, tip), QPointF(12.5, base)});
        p.end();
        arrow.save(dir + (down ? QStringLiteral("/arrow-down.png") : QStringLiteral("/arrow-up.png")));
    }

    // .ico: a directory followed by one PNG per size
    const QList<int> sizes = {16, 24, 32, 48, 64, 256};
    QList<QByteArray> images;
    for (const int s : sizes)
        images << png(s);
    QFile ico(dir + QStringLiteral("/xvmediaeditor.ico"));
    if (!ico.open(QIODevice::WriteOnly))
        return 1;
    QDataStream s(&ico);
    s.setByteOrder(QDataStream::LittleEndian);
    s << quint16(0) << quint16(1) << quint16(sizes.size());
    quint32 offset = quint32(6 + 16 * sizes.size());
    for (qsizetype i = 0; i < sizes.size(); ++i) {
        const auto side = quint8(sizes[i] == 256 ? 0 : sizes[i]);
        s << side << side << quint8(0) << quint8(0) << quint16(1) << quint16(32) << quint32(images[i].size()) << offset;
        offset += quint32(images[i].size());
    }
    for (const QByteArray &i : images)
        ico.write(i);
    return 0;
}
