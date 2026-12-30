#pragma once

#include <XvMedia/XvSettings.h>

#include <QImage>
#include <QWidget>

// Shows a picture. While cropping it is the source with a frame that can be moved and resized;
// otherwise the result, on which the logo can be placed.
class PreviewCanvas : public QWidget {
    Q_OBJECT
public:
    explicit PreviewCanvas(QWidget *parent = nullptr);

    void showSource(const QImage &image, QSize pixels, const XvCrop &crop); // pixels: size of the source
    void showResult(const QImage &image, const XvLogo &logo);
    void showMessage(const QString &text);

    void setCrop(const XvCrop &crop);
    void setCropAspect(double aspect); // width / height as seen, 0: any
    void setPixelAspect(double aspect) { m_pixelAspect = aspect > 0 ? aspect : 1; } // of the source
    void setLogo(const XvLogo &logo);

    QSize sizeHint() const override { return {640, 400}; }

signals:
    void cropChanged(const XvCrop &crop);
    void logoChanged(const XvLogo &logo);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    enum Part { None = 0, Left = 1, Right = 2, Top = 4, Bottom = 8, Inside = 16, New = 32 };

    QRectF imageArea() const;       // where the picture is in the widget
    QRectF cropArea() const;        // the kept part in the widget
    QRectF logoArea() const;
    int partAt(QPointF where) const;
    void drag(QPointF where);
    void updateCursor(int part);

    QImage m_image, m_logoImage;
    QString m_logoPath, m_message;
    bool m_cropping = false;
    QSize m_pixels;
    XvCrop m_crop;
    XvLogo m_logo;
    double m_aspect = 0, m_pixelAspect = 1;

    int m_part = None;
    QPointF m_start;
    QRectF m_startArea; // in pixels of the source, or the logo in the widget
};
