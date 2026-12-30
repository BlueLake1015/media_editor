#include "Theme.h"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>

#include <algorithm>
#include <cmath>

void Theme::apply(QApplication &app)
{
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QPalette p;
    p.setColor(QPalette::Window, panel);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, QColor(0x14, 0x15, 0x18));
    p.setColor(QPalette::AlternateBase, panel);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, raised);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, Qt::white);
    p.setColor(QPalette::ToolTipBase, raised);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, dim);
    p.setColor(QPalette::Highlight, accent);
    p.setColor(QPalette::HighlightedText, Qt::black);
    p.setColor(QPalette::Link, accent);
    p.setColor(QPalette::Light, line);
    p.setColor(QPalette::Mid, line);
    p.setColor(QPalette::Dark, frame);
    p.setColor(QPalette::Shadow, Qt::black);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, QColor(0x5a, 0x5f, 0x68));
    app.setPalette(p);

    app.setStyleSheet(QStringLiteral(R"(
        QDialogButtonBox { dialogbuttonbox-buttons-have-icons: 0; }
        QAbstractItemView { outline: 0; border: 1px solid #2a2d33; }
        QMenu { background: #202227; border: 1px solid #3a3e46; padding: 4px 0; }
        QMenu::item { padding: 5px 28px 5px 26px; color: #d6d9de; }
        QMenu::item:selected { background: #3a3323; color: #ffc857; }
        QMenu::item:disabled { color: #5a5f68; }
        QMenu::separator { height: 1px; background: #33373e; margin: 4px 8px; }
        QToolTip { background: #2c3036; color: #d6d9de; border: 1px solid #454a53; padding: 3px 5px; }
        QScrollArea { border: 0; }
        QScrollBar:vertical { background: transparent; width: 9px; margin: 0; }
        QScrollBar::handle:vertical { background: #42474f; border-radius: 3px; min-height: 28px; margin: 1px; }
        QScrollBar::handle:vertical:hover { background: #5a606a; }
        QScrollBar:horizontal { background: transparent; height: 9px; margin: 0; }
        QScrollBar::handle:horizontal { background: #42474f; border-radius: 3px; min-width: 28px; margin: 1px; }
        QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }
        QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
        QSlider::groove:horizontal { height: 4px; background: #0f1013; border-radius: 2px; }
        QSlider::sub-page:horizontal { background: #f7b52c; border-radius: 2px; }
        QSlider::sub-page:horizontal:disabled { background: #4a4d53; }
        QSlider::handle:horizontal { width: 12px; height: 12px; margin: -4px 0; border-radius: 6px; background: #e8eaed; }
        QSlider::handle:horizontal:hover { background: #ffd27a; }
        QSlider::handle:disabled { background: #6a6f78; }
        QCheckBox::indicator, QTreeView::indicator, QListView::indicator { width: 13px; height: 13px; border: 1px solid #5c626c; border-radius: 2px; background: #14151a; }
        QCheckBox::indicator:hover { border-color: #ffd27a; }
        QCheckBox::indicator:checked, QTreeView::indicator:checked, QListView::indicator:checked { background: #f7b52c; border-color: #f7b52c; image: url(:/check.png); }
        QCheckBox::indicator:disabled { border-color: #3a3e46; }
        QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { background: #14151a; border: 1px solid #3a3e46; border-radius: 3px; padding: 4px 6px; min-height: 16px; }
        QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus { border-color: #f7b52c; }
        QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled { color: #5a5f68; border-color: #2c3036; }
        QComboBox::drop-down { border: 0; width: 20px; }
        QComboBox::down-arrow { image: url(:/arrow-down.png); width: 10px; height: 10px; }
        QComboBox QAbstractItemView { background: #202227; selection-background-color: #3a3323; selection-color: #ffc857; }
        QSpinBox::up-button, QDoubleSpinBox::up-button { border: 0; width: 16px; subcontrol-position: top right; }
        QSpinBox::down-button, QDoubleSpinBox::down-button { border: 0; width: 16px; subcontrol-position: bottom right; }
        QSpinBox::up-arrow, QDoubleSpinBox::up-arrow { image: url(:/arrow-up.png); width: 8px; height: 8px; }
        QSpinBox::down-arrow, QDoubleSpinBox::down-arrow { image: url(:/arrow-down.png); width: 8px; height: 8px; }
        QPushButton, QToolButton { background: #2c3036; border: 1px solid #3f444d; border-radius: 3px; padding: 5px 12px; }
        QPushButton:hover, QToolButton:hover { background: #363b43; border-color: #5a606a; }
        QPushButton:pressed, QToolButton:pressed { background: #23262b; }
        QPushButton:checked, QToolButton:checked { background: #3a3323; border-color: #f7b52c; color: #ffc857; }
        QPushButton:disabled, QToolButton:disabled { color: #5a5f68; border-color: #2c3036; background: #212429; }
        QPushButton:focus, QToolButton:focus { border-color: #b98a2b; }
        QPushButton#primary { background: #f7b52c; border-color: #f7b52c; color: #17181b; font-weight: 600; padding: 6px 22px; }
        QPushButton#primary:hover { background: #ffc857; }
        QPushButton#primary:disabled { background: #4a4030; border-color: #4a4030; color: #8a8068; }
        QTabWidget::pane { border: 0; border-top: 1px solid #2f333a; }
        QTabBar::tab { background: transparent; color: #969ca6; padding: 8px 14px; border-bottom: 2px solid transparent; }
        QTabBar::tab:hover { color: #d6d9de; }
        QTabBar::tab:selected { color: #ffc857; border-bottom-color: #f7b52c; }
        QTreeView::item { padding: 4px 2px; }
        QTreeView::item:selected, QListView::item:selected { background: #3a3323; color: #ffc857; }
        QTreeView::item:hover:!selected { background: #24272c; }
        QProgressBar { background: #0f1013; border: 0; border-radius: 3px; height: 6px; }
        QProgressBar::chunk { background: #f7b52c; border-radius: 3px; }
        QSplitter::handle { background: #111215; }
        QLabel#heading { color: #ffc857; font-weight: 600; }
        QLabel#hint { color: #848a94; }
        QLabel#error { color: #e05a5a; }
    )"));
}

QString formatTime(double seconds, bool fractions)
{
    const double value = std::isfinite(seconds) ? std::max(seconds, 0.0) : 0;
    const qint64 tenths = fractions ? qint64(value * 10) : qint64(value) * 10;
    const qint64 s = tenths / 10;
    const QString minSec = QStringLiteral("%1:%2").arg(s / 60 % 60, 2, 10, QLatin1Char('0')).arg(s % 60, 2, 10, QLatin1Char('0'));
    QString out = s >= 3600 ? QStringLiteral("%1:%2").arg(s / 3600).arg(minSec) : minSec;
    if (fractions)
        out += QStringLiteral(".%1").arg(tenths % 10);
    return out;
}

QString formatSize(qint64 bytes)
{
    const double b = double(bytes);
    if (bytes < 1000 * 1000)
        return QStringLiteral("%1 kB").arg(std::ceil(b / 1000), 0, 'f', 0);
    if (bytes < 1000LL * 1000 * 1000)
        return QStringLiteral("%1 MB").arg(b / 1e6, 0, 'f', 1);
    return QStringLiteral("%1 GB").arg(b / 1e9, 0, 'f', 2);
}
