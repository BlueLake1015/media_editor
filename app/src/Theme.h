#pragma once

#include <QColor>
#include <QString>

class QApplication;

// Colours of the dark skin, the same as those of XvPlayer.
namespace Theme {
inline const QColor frame{0x0d, 0x0e, 0x10};
inline const QColor panel{0x1b, 0x1d, 0x21};
inline const QColor raised{0x2c, 0x30, 0x36};
inline const QColor line{0x35, 0x39, 0x40};
inline const QColor text{0xd6, 0xd9, 0xde};
inline const QColor dim{0x84, 0x8a, 0x94};
inline const QColor accent{0xf7, 0xb5, 0x2c};
inline const QColor good{0x6c, 0xc0, 0x7a};
inline const QColor danger{0xe0, 0x5a, 0x5a};

void apply(QApplication &app);
} // namespace Theme

QString formatTime(double seconds, bool fractions = false); // "1:02:03" or "02:03.4"
QString formatSize(qint64 bytes);                            // "12.3 MB"
