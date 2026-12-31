#pragma once

#include <QIcon>

class QPainter;
class QRectF;

enum class Icon { Add, Disc, Remove, Up, Down, Folder, Start, Pause, Stop, Film, Note, Record };

QIcon icon(Icon which);                    // for buttons, with a grey version for disabled ones
void drawIcon(QPainter &p, Icon which, const QRectF &where, const QColor &colour);
void drawLogo(QPainter &p, const QRectF &where); // of the program
QIcon appIcon();
