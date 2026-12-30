#include "PreviewCanvas.h"

#include "Theme.h"

#include <QImageReader>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

static constexpr int margin = 12;    // around the picture, for the handles
static constexpr double reach = 9;   // of a handle for the mouse
static constexpr int smallest = 16;  // pixels of the source

PreviewCanvas::PreviewCanvas(QWidget *parent) : QWidget(parent)
{
    setMinimumSize(240, 160);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
}

void PreviewCanvas::showSource(const QImage &image, QSize pixels, const XvCrop &crop)
{
    m_image = image;
    m_pixels = pixels;
    m_message.clear();
    m_cropping = true;
    if (m_part == None)
        m_crop = crop;
    update();
}

void PreviewCanvas::showResult(const QImage &image, const XvLogo &logo)
{
    m_image = image;
    m_message.clear();
    m_cropping = false;
    if (m_part == None)
        setLogo(logo);
    update();
}

void PreviewCanvas::showMessage(const QString &text)
{
    m_image = {};
    m_message = text;
    update();
}

void PreviewCanvas::setCrop(const XvCrop &crop)
{
    if (m_part == None)
        m_crop = crop;
    update();
}

void PreviewCanvas::setCropAspect(double aspect)
{
    m_aspect = aspect;
}

void PreviewCanvas::setLogo(const XvLogo &logo)
{
    m_logo = logo;
    const QString path = QString::fromStdString(logo.path);
    if (path != m_logoPath) {
        m_logoPath = path;
        QImageReader reader(path);
        reader.setAutoTransform(true);
        m_logoImage = reader.read();
        if (m_logoImage.isNull() && !path.isEmpty()) { // a format that only the converter knows
            m_logoImage = QImage(200, 100, QImage::Format_ARGB32_Premultiplied);
            m_logoImage.fill(QColor(0xf7, 0xb5, 0x2c, 90));
        }
    }
    update();
}

QRectF PreviewCanvas::imageArea() const
{
    if (m_image.isNull())
        return {};
    const QRectF room = QRectF(rect()).adjusted(margin, margin, -margin, -margin);
    QRectF area(QPointF(), QSizeF(m_image.size()).scaled(room.size(), Qt::KeepAspectRatio));
    area.moveCenter(room.center());
    return area;
}

QRectF PreviewCanvas::cropArea() const
{
    const QRectF area = imageArea();
    if (!m_crop.isSet() || m_pixels.isEmpty())
        return area;
    const double sx = area.width() / m_pixels.width(), sy = area.height() / m_pixels.height();
    return {area.left() + m_crop.x * sx, area.top() + m_crop.y * sy, m_crop.width * sx, m_crop.height * sy};
}

QRectF PreviewCanvas::logoArea() const
{
    if (m_cropping || !m_logo.isSet() || m_logoImage.isNull() || m_image.isNull())
        return {};
    const QRectF area = imageArea();
    const double width = area.width() * m_logo.width;
    const double height = width * m_logoImage.height() / m_logoImage.width();
    return {area.left() + (area.width() - width) * m_logo.x, area.top() + (area.height() - height) * m_logo.y, width, height};
}

void PreviewCanvas::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), Theme::frame);
    if (m_image.isNull()) {
        p.setPen(Theme::dim);
        p.drawText(rect().adjusted(24, 24, -24, -24), Qt::AlignCenter | Qt::TextWordWrap, m_message);
        return;
    }
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF area = imageArea();
    p.drawImage(area, m_image);

    if (m_cropping) {
        const QRectF crop = cropArea();
        QPainterPath outside;
        outside.addRect(area);
        QPainterPath inside;
        inside.addRect(crop);
        p.fillPath(outside.subtracted(inside), QColor(0, 0, 0, 160));
        p.setPen(QPen(QColor(255, 255, 255, 70), 1));
        for (int i = 1; i < 3; ++i) {
            const double x = crop.left() + crop.width() * i / 3, y = crop.top() + crop.height() * i / 3;
            p.drawLine(QPointF(x, crop.top()), QPointF(x, crop.bottom()));
            p.drawLine(QPointF(crop.left(), y), QPointF(crop.right(), y));
        }
        p.setPen(QPen(Theme::accent, 1.5));
        p.drawRect(crop);
        p.setPen(QPen(Theme::frame, 1));
        p.setBrush(Theme::accent);
        for (const double x : {crop.left(), crop.center().x(), crop.right()})
            for (const double y : {crop.top(), crop.center().y(), crop.bottom()})
                if (QPointF(x, y) != crop.center())
                    p.drawRect(QRectF(x - 4, y - 4, 8, 8));
        return;
    }
    if (const QRectF logo = logoArea(); !logo.isEmpty()) {
        p.setClipRect(area);
        p.setOpacity(m_logo.opacity);
        p.drawImage(logo, m_logoImage);
        p.setOpacity(1);
        p.setClipping(false);
        p.setPen(QPen(Theme::accent, 1, Qt::DashLine));
        p.drawRect(logo);
        p.setPen(QPen(Theme::frame, 1));
        p.setBrush(Theme::accent);
        p.drawRect(QRectF(logo.right() - 4, logo.bottom() - 4, 8, 8));
    }
}

int PreviewCanvas::partAt(QPointF where) const
{
    if (m_image.isNull())
        return None;
    if (!m_cropping) {
        const QRectF logo = logoArea();
        if (logo.isEmpty())
            return None;
        if (std::hypot(where.x() - logo.right(), where.y() - logo.bottom()) < reach)
            return Right | Bottom;
        return logo.contains(where) ? Inside : None;
    }
    const QRectF crop = cropArea();
    if (!crop.adjusted(-reach, -reach, reach, reach).contains(where))
        return imageArea().contains(where) ? New : None;
    int part = None;
    if (std::abs(where.x() - crop.left()) < reach)
        part |= Left;
    else if (std::abs(where.x() - crop.right()) < reach)
        part |= Right;
    if (std::abs(where.y() - crop.top()) < reach)
        part |= Top;
    else if (std::abs(where.y() - crop.bottom()) < reach)
        part |= Bottom;
    return part ? part : m_crop.isSet() ? Inside : New;
}

void PreviewCanvas::updateCursor(int part)
{
    switch (part) {
    case Left:
    case Right: setCursor(Qt::SizeHorCursor); break;
    case Top:
    case Bottom: setCursor(Qt::SizeVerCursor); break;
    case Left | Top:
    case Right | Bottom: setCursor(Qt::SizeFDiagCursor); break;
    case Right | Top:
    case Left | Bottom: setCursor(Qt::SizeBDiagCursor); break;
    case Inside: setCursor(Qt::SizeAllCursor); break;
    case New: setCursor(Qt::CrossCursor); break;
    default: unsetCursor(); break;
    }
}

void PreviewCanvas::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    m_part = partAt(event->position());
    m_start = event->position();
    if (m_cropping)
        m_startArea = m_crop.isSet() ? QRectF(m_crop.x, m_crop.y, m_crop.width, m_crop.height) : QRectF(QPointF(), QSizeF(m_pixels));
    else
        m_startArea = logoArea();
}

void PreviewCanvas::mouseMoveEvent(QMouseEvent *event)
{
    if (m_part != None)
        drag(event->position());
    else
        updateCursor(partAt(event->position()));
}

void PreviewCanvas::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        m_part = None;
    updateCursor(partAt(event->position()));
}

void PreviewCanvas::leaveEvent(QEvent *)
{
    if (m_part == None)
        unsetCursor();
}

void PreviewCanvas::drag(QPointF where)
{
    const QRectF area = imageArea();
    if (area.isEmpty())
        return;
    if (!m_cropping) {
        const QPointF moved = where - m_start;
        if (m_part == Inside) {
            const double freeX = area.width() - m_startArea.width(), freeY = area.height() - m_startArea.height();
            if (freeX > 0)
                m_logo.x = std::clamp((m_startArea.left() + moved.x() - area.left()) / freeX, 0.0, 1.0);
            if (freeY > 0)
                m_logo.y = std::clamp((m_startArea.top() + moved.y() - area.top()) / freeY, 0.0, 1.0);
        } else {
            // The other corner stays where it is
            const double ratio = m_startArea.height() / m_startArea.width();
            const double most = std::min(area.right() - m_startArea.left(), (area.bottom() - m_startArea.top()) / ratio);
            const double width = std::clamp(m_startArea.width() + moved.x(), std::min(8.0, most), most);
            m_logo.width = width / area.width();
            const double freeX = area.width() - width, freeY = area.height() - width * ratio;
            m_logo.x = freeX > 0.5 ? std::clamp((m_startArea.left() - area.left()) / freeX, 0.0, 1.0) : 0.5;
            m_logo.y = freeY > 0.5 ? std::clamp((m_startArea.top() - area.top()) / freeY, 0.0, 1.0) : 0.5;
        }
        update();
        emit logoChanged(m_logo);
        return;
    }

    // In pixels of the source
    const double sx = m_pixels.width() / area.width(), sy = m_pixels.height() / area.height();
    const QPointF moved((where.x() - m_start.x()) * sx, (where.y() - m_start.y()) * sy);
    const QRectF all(0, 0, m_pixels.width(), m_pixels.height());
    const double aspect = m_aspect > 0 ? m_aspect / m_pixelAspect : 0; // width / height in pixels
    QRectF r = m_startArea;
    int part = m_part;
    if (part == New) {
        const QPointF from((m_start.x() - area.left()) * sx, (m_start.y() - area.top()) * sy);
        r = QRectF(from, QSizeF(0, 0));
        part = (moved.x() < 0 ? Left : Right) | (moved.y() < 0 ? Top : Bottom);
    }
    if (part == Inside) {
        r.translate(moved);
        r.moveLeft(std::clamp(r.left(), 0.0, all.width() - r.width()));
        r.moveTop(std::clamp(r.top(), 0.0, all.height() - r.height()));
    } else {
        // The opposite side stays, with a fixed shape also the middle of the other direction
        const double fixedX = part & Left ? r.right() : part & Right ? r.left() : r.center().x();
        const double fixedY = part & Top ? r.bottom() : part & Bottom ? r.top() : r.center().y();
        const double roomX = part & Left ? fixedX : part & Right ? all.width() - fixedX : 2 * std::min(fixedX, all.width() - fixedX);
        const double roomY = part & Top ? fixedY : part & Bottom ? all.height() - fixedY : 2 * std::min(fixedY, all.height() - fixedY);
        double w = r.width() + (part & Left ? -moved.x() : part & Right ? moved.x() : 0);
        double h = r.height() + (part & Top ? -moved.y() : part & Bottom ? moved.y() : 0);
        if (aspect > 0) {
            if (part & (Left | Right) && part & (Top | Bottom))
                w = std::max(w, h * aspect);
            else if (part & (Top | Bottom))
                w = h * aspect;
            w = std::clamp(w, double(smallest), std::min(roomX, roomY * aspect));
            h = w / aspect;
        } else {
            if (part & (Left | Right))
                w = std::clamp(w, std::min(double(smallest), roomX), roomX);
            if (part & (Top | Bottom))
                h = std::clamp(h, std::min(double(smallest), roomY), roomY);
        }
        r = QRectF(part & Left ? fixedX - w : part & Right ? fixedX : fixedX - w / 2, part & Top ? fixedY - h : part & Bottom ? fixedY : fixedY - h / 2, w, h);
    }
    // Even numbers, as most formats need them
    const auto even = [](double v) { return int(std::lround(v / 2)) * 2; };
    XvCrop c;
    c.x = std::clamp(even(r.left()), 0, m_pixels.width() - 2);
    c.y = std::clamp(even(r.top()), 0, m_pixels.height() - 2);
    c.width = std::clamp(even(r.width()), 2, m_pixels.width() - c.x);
    c.height = std::clamp(even(r.height()), 2, m_pixels.height() - c.y);
    if (c.width == m_pixels.width() && c.height == m_pixels.height())
        c = {};
    if (c == m_crop)
        return;
    m_crop = c;
    update();
    emit cropChanged(m_crop);
}
