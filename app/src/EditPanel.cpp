#include "EditPanel.h"

#include "MediaLoader.h"

#include <XvMedia/XvPreview.h>

#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

static QLabel *heading(const QString &text)
{
    auto *l = new QLabel(text);
    l->setObjectName(QStringLiteral("heading"));
    return l;
}

static QSpinBox *pixels(const QString &special = {})
{
    auto *s = new QSpinBox;
    s->setRange(0, 16384);
    s->setSingleStep(2);
    s->setKeyboardTracking(false);
    s->setSpecialValueText(special);
    s->setMinimumWidth(80);
    return s;
}

EditPanel::EditPanel(QWidget *parent)
    : QWidget(parent), m_note(new QLabel), m_content(new QWidget), m_aspect(new QComboBox), m_left(pixels()), m_top(pixels()), m_width(pixels()),
      m_height(pixels()), m_sizes(new QComboBox), m_fit(new QComboBox), m_newWidth(pixels(tr("auto"))), m_newHeight(pixels(tr("auto"))),
      m_logoPath(new QLineEdit), m_logoRemove(new QPushButton(tr("Remove"))), m_logoWidth(new QSlider(Qt::Horizontal)),
      m_logoOpacity(new QSlider(Qt::Horizontal)), m_logoWidthText(new QLabel), m_logoOpacityText(new QLabel), m_logoDetails(new QWidget)
{
    auto *column = new QVBoxLayout(m_content);
    column->setContentsMargins(14, 12, 14, 12);
    column->setSpacing(8);

    // Crop
    column->addWidget(heading(tr("Crop")));
    for (const auto &[text, value] : {std::pair(tr("Any shape"), 0.0), std::pair(tr("As the source"), -1.0), std::pair(tr("16:9"), 16.0 / 9), std::pair(tr("9:16 (vertical)"), 9.0 / 16),
                                      std::pair(tr("4:3"), 4.0 / 3), std::pair(tr("1:1 (square)"), 1.0), std::pair(tr("4:5"), 0.8), std::pair(tr("21:9"), 21.0 / 9), std::pair(tr("2.39:1 (cinema)"), 2.39)})
        m_aspect->addItem(text, value);
    auto *crop = new QGridLayout;
    crop->setHorizontalSpacing(8);
    crop->addWidget(new QLabel(tr("Shape")), 0, 0);
    crop->addWidget(m_aspect, 0, 1, 1, 3);
    crop->addWidget(new QLabel(tr("Left")), 1, 0);
    crop->addWidget(m_left, 1, 1);
    crop->addWidget(new QLabel(tr("Top")), 1, 2);
    crop->addWidget(m_top, 1, 3);
    crop->addWidget(new QLabel(tr("Width")), 2, 0);
    crop->addWidget(m_width, 2, 1);
    crop->addWidget(new QLabel(tr("Height")), 2, 2);
    crop->addWidget(m_height, 2, 3);
    auto *cropReset = new QPushButton(tr("Whole picture"));
    crop->addWidget(cropReset, 3, 1, 1, 3);
    crop->setColumnStretch(1, 1);
    crop->setColumnStretch(3, 1);
    column->addLayout(crop);
    column->addSpacing(10);

    // Size
    column->addWidget(heading(tr("Resize")));
    m_sizes->addItem(QString(), QSize());
    for (const auto &[text, size] : {std::pair(tr("4K, 3840 × 2160"), QSize(3840, 2160)), std::pair(tr("1440p, 2560 × 1440"), QSize(2560, 1440)),
                                     std::pair(tr("Full HD, 1920 × 1080"), QSize(1920, 1080)), std::pair(tr("HD, 1280 × 720"), QSize(1280, 720)),
                                     std::pair(tr("480p, 854 × 480"), QSize(854, 480)), std::pair(tr("360p, 640 × 360"), QSize(640, 360)),
                                     std::pair(tr("Vertical, 1080 × 1920"), QSize(1080, 1920)), std::pair(tr("Square, 1080 × 1080"), QSize(1080, 1080))})
        m_sizes->addItem(text, size);
    m_sizes->addItem(tr("Other size"), QSize(-1, -1));
    m_fit->addItem(tr("Keep shape, up to this size"), int(XvFit::Fit));
    m_fit->addItem(tr("Keep shape, add black borders"), int(XvFit::Pad));
    m_fit->addItem(tr("Fill and cut off the rest"), int(XvFit::Fill));
    m_fit->addItem(tr("Stretch"), int(XvFit::Stretch));
    auto *size = new QGridLayout;
    size->setHorizontalSpacing(8);
    size->addWidget(new QLabel(tr("Size")), 0, 0);
    size->addWidget(m_sizes, 0, 1, 1, 3);
    size->addWidget(new QLabel(tr("Width")), 1, 0);
    size->addWidget(m_newWidth, 1, 1);
    size->addWidget(new QLabel(tr("Height")), 1, 2);
    size->addWidget(m_newHeight, 1, 3);
    size->addWidget(new QLabel(tr("Method")), 2, 0);
    size->addWidget(m_fit, 2, 1, 1, 3);
    size->setColumnStretch(1, 1);
    size->setColumnStretch(3, 1);
    column->addLayout(size);
    column->addSpacing(10);

    // Logo
    column->addWidget(heading(tr("Logo")));
    auto *logo = new QHBoxLayout;
    m_logoPath->setReadOnly(true);
    m_logoPath->setPlaceholderText(tr("No logo"));
    auto *browse = new QPushButton(tr("Choose…"));
    logo->addWidget(m_logoPath, 1);
    logo->addWidget(browse);
    logo->addWidget(m_logoRemove);
    column->addLayout(logo);
    auto *details = new QGridLayout(m_logoDetails);
    details->setContentsMargins(0, 0, 0, 0);
    m_logoWidth->setRange(1, 100);
    m_logoOpacity->setRange(5, 100);
    for (QLabel *l : {m_logoWidthText, m_logoOpacityText})
        l->setMinimumWidth(40);
    details->addWidget(new QLabel(tr("Width")), 0, 0);
    details->addWidget(m_logoWidth, 0, 1);
    details->addWidget(m_logoWidthText, 0, 2);
    details->addWidget(new QLabel(tr("Opacity")), 1, 0);
    details->addWidget(m_logoOpacity, 1, 1);
    details->addWidget(m_logoOpacityText, 1, 2);
    details->addWidget(new QLabel(tr("Position")), 2, 0, Qt::AlignTop);
    auto *places = new QGridLayout;
    places->setSpacing(4);
    const QStringList names{tr("top left"), tr("top"), tr("top right"), tr("left"), tr("centre"), tr("right"), tr("bottom left"), tr("bottom"), tr("bottom right")};
    for (int i = 0; i < 9; ++i) {
        auto *b = new QPushButton;
        b->setFixedSize(34, 24);
        b->setToolTip(names[i]);
        b->setAccessibleName(names[i]);
        b->setText(QString::fromUtf8(i == 4 ? "•" : "·"));
        places->addWidget(b, i / 3, i % 3);
        connect(b, &QPushButton::clicked, this, [this, i] {
            static const double x[] = {0.03, 0.5, 0.97}, y[] = {0.04, 0.5, 0.96};
            m_edit.logo.x = x[i % 3];
            m_edit.logo.y = y[i / 3];
            emit resultWanted();
            changed();
        });
    }
    places->setColumnStretch(3, 1);
    details->addLayout(places, 2, 1, 1, 2);
    auto *hint = new QLabel(tr("The logo can also be moved and resized in the picture."));
    hint->setObjectName(QStringLiteral("hint"));
    hint->setWordWrap(true);
    details->addWidget(hint, 3, 0, 1, 3);
    column->addWidget(m_logoDetails);
    column->addSpacing(10);

    auto *all = new QPushButton(tr("Use these edits for all files"));
    column->addWidget(all);
    column->addStretch();

    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(m_content);
    m_note->setObjectName(QStringLiteral("hint"));
    m_note->setWordWrap(true);
    m_note->setContentsMargins(14, 12, 14, 0);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_note);
    layout->addWidget(scroll, 1);

    connect(m_aspect, &QComboBox::activated, this, [this] {
        emit cropAspectChanged(aspect());
        emit cropWanted();
        fitCropToAspect();
    });
    for (QSpinBox *s : {m_left, m_top, m_width, m_height})
        connect(s, &QSpinBox::valueChanged, this, [this, s] {
            if (m_updating)
                return;
            XvCrop c{m_left->value(), m_top->value(), m_width->value(), m_height->value()};
            const double ratio = aspect() / std::max(0.01, m_track.pixelAspect);
            if (ratio > 0 && s == m_width)
                c.height = int(std::lround(c.width / ratio / 2)) * 2;
            else if (ratio > 0 && s == m_height)
                c.width = int(std::lround(c.height * ratio / 2)) * 2;
            c.width = std::clamp(c.width, 2, m_track.width);
            c.height = std::clamp(c.height, 2, m_track.height);
            c.x = std::clamp(c.x, 0, m_track.width - c.width);
            c.y = std::clamp(c.y, 0, m_track.height - c.height);
            m_edit.crop = c.width == m_track.width && c.height == m_track.height ? XvCrop() : c;
            emit cropWanted();
            changed();
        });
    connect(cropReset, &QPushButton::clicked, this, [this] {
        m_aspect->setCurrentIndex(0);
        emit cropAspectChanged(0);
        m_edit.crop = {};
        changed();
    });
    connect(m_sizes, &QComboBox::activated, this, [this](int i) {
        const QSize s = m_sizes->itemData(i).toSize();
        if (i == 0)
            m_edit.size = {};
        else if (s.width() > 0)
            m_edit.size = {s.width(), s.height(), m_edit.size.isSet() ? m_edit.size.fit : XvFit::Fit, true};
        else if (!m_edit.size.isSet()) {
            const XvPictureSize now = XvResultSize(m_track, m_edit, m_output);
            m_edit.size = {now.width, now.height, XvFit::Fit, true};
        }
        emit resultWanted();
        changed();
        if (i == m_sizes->count() - 1)
            m_newWidth->setFocus();
    });
    for (QSpinBox *s : {m_newWidth, m_newHeight})
        connect(s, &QSpinBox::valueChanged, this, [this] {
            if (m_updating)
                return;
            m_edit.size.width = m_newWidth->value();
            m_edit.size.height = m_newHeight->value();
            emit resultWanted();
            changed();
        });
    connect(m_fit, &QComboBox::activated, this, [this] {
        m_edit.size.fit = XvFit(m_fit->currentData().toInt());
        emit resultWanted();
        changed();
    });
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString file = QFileDialog::getOpenFileName(this, tr("Logo"), {}, tr("Pictures (*.png *.jpg *.jpeg *.webp *.bmp *.gif *.tif *.tiff *.svg);;All files (*)"));
        if (!file.isEmpty())
            chooseLogo(file);
    });
    connect(m_logoRemove, &QPushButton::clicked, this, [this] {
        m_edit.logo = {};
        changed();
    });
    connect(m_logoWidth, &QSlider::valueChanged, this, [this](int v) {
        if (m_updating)
            return;
        m_edit.logo.width = v / 100.0;
        emit resultWanted();
        changed();
    });
    connect(m_logoOpacity, &QSlider::valueChanged, this, [this](int v) {
        if (m_updating)
            return;
        m_edit.logo.opacity = v / 100.0;
        emit resultWanted();
        changed();
    });
    connect(all, &QPushButton::clicked, this, &EditPanel::applyToAll);
    setSource(nullptr, {});
}

void EditPanel::chooseLogo(const QString &path)
{
    m_edit.logo.path = path.toStdString();
    emit resultWanted();
    changed();
}

double EditPanel::aspect() const
{
    const double a = m_aspect->currentData().toDouble();
    return a < 0 ? m_track.width * m_track.pixelAspect / std::max(1, m_track.height) : a;
}

// The largest part of this shape around the middle of the present one
void EditPanel::fitCropToAspect()
{
    const double ratio = aspect() / m_track.pixelAspect;
    if (ratio <= 0 || m_track.width <= 0)
        return;
    const XvCrop old = m_edit.crop.isSet() ? m_edit.crop : XvCrop{0, 0, m_track.width, m_track.height};
    XvCrop c;
    c.width = int(std::min(double(old.width), old.height * ratio) / 2) * 2;
    c.height = int(std::min(double(old.height), old.width / ratio) / 2) * 2;
    c.x = (old.x + (old.width - c.width) / 2) / 2 * 2;
    c.y = (old.y + (old.height - c.height) / 2) / 2 * 2;
    m_edit.crop = c.width == m_track.width && c.height == m_track.height ? XvCrop() : c;
    changed();
}

void EditPanel::setSource(const Source *source, const XvOutputSettings &output)
{
    const XvTrack *video = source && source->isReadable() ? source->video() : nullptr;
    m_output = output;
    m_track = video ? *video : XvTrack();
    m_edit = video ? source->edit : XvEdit();
    const bool encodes = output.video.encoder != XvCopy && output.video.encoder != XvNone;
    m_content->setEnabled(video && encodes);
    m_note->setVisible(!video || !encodes);
    m_note->setText(!video ? tr("Choose a video to edit it.")
                           : output.video.encoder == XvCopy ? tr("The chosen format copies the video without encoding, so it cannot be edited. Choose another format to crop, resize or add a logo.")
                                                            : tr("The chosen format has no video."));
    show();
}

void EditPanel::setCrop(const XvCrop &crop)
{
    m_edit.crop = crop;
    changed();
}

void EditPanel::setLogo(const XvLogo &logo)
{
    m_edit.logo = logo;
    changed();
}

void EditPanel::changed()
{
    show();
    emit editChanged(m_edit);
}

void EditPanel::show()
{
    m_updating = true;
    const XvCrop c = m_edit.crop.isSet() ? m_edit.crop : XvCrop{0, 0, m_track.width, m_track.height};
    m_left->setValue(c.x);
    m_top->setValue(c.y);
    m_width->setValue(c.width);
    m_height->setValue(c.height);

    const XvSize &general = m_output.video.size;
    m_sizes->setItemText(0, !general.isSet()           ? tr("Do not resize")
                             : general.width == 0      ? tr("As in the format (%1 high)").arg(general.height)
                             : general.height == 0     ? tr("As in the format (%1 wide)").arg(general.width)
                                                       : tr("As in the format (%1 × %2)").arg(general.width).arg(general.height));
    int row = m_edit.size.isSet() ? m_sizes->count() - 1 : 0;
    for (int i = 1; m_edit.size.isSet() && i < m_sizes->count() - 1; ++i)
        if (m_sizes->itemData(i).toSize() == QSize(m_edit.size.width, m_edit.size.height))
            row = i;
    if (!(m_edit.size.isSet() && m_newWidth->hasFocus()))
        m_sizes->setCurrentIndex(row);
    m_newWidth->setValue(m_edit.size.width);
    m_newHeight->setValue(m_edit.size.height);
    m_fit->setCurrentIndex(m_fit->findData(int(m_edit.size.fit)));
    for (QWidget *w : std::initializer_list<QWidget *>{m_newWidth, m_newHeight, m_fit})
        w->setEnabled(m_edit.size.isSet());

    const XvLogo &l = m_edit.logo;
    m_logoPath->setText(QFileInfo(QString::fromStdString(l.path)).fileName());
    m_logoPath->setToolTip(QString::fromStdString(l.path));
    m_logoRemove->setEnabled(!l.path.empty());
    m_logoDetails->setVisible(!l.path.empty());
    m_logoWidth->setValue(int(std::lround(l.width * 100)));
    m_logoOpacity->setValue(int(std::lround(l.opacity * 100)));
    m_logoWidthText->setText(tr("%1 %").arg(m_logoWidth->value()));
    m_logoOpacityText->setText(tr("%1 %").arg(m_logoOpacity->value()));
    m_updating = false;
}
