#include "RecordDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

static QString nameOf(const XvDevice &d)
{
    const QString name = QString::fromStdString(d.name);
    switch (d.kind) {
    case XvDeviceKind::Screen: return name;
    case XvDeviceKind::Camera: return QObject::tr("Camera: %1").arg(name);
    case XvDeviceKind::Microphone: return QObject::tr("Microphone: %1").arg(name);
    case XvDeviceKind::SystemSound: return QObject::tr("What the computer plays: %1").arg(name.startsWith(QStringLiteral("Monitor of ")) ? name.mid(11) : name);
    }
    return name;
}

RecordDialog::RecordDialog(QWidget *parent)
    : QDialog(parent), m_picture(new QComboBox), m_size(new QComboBox), m_rate(new QComboBox), m_sound(new QListWidget),
      m_cursor(new QCheckBox(tr("Mouse pointer"))), m_minimize(new QCheckBox(tr("Minimize this program while recording"))), m_note(new QLabel),
      m_sizeName(new QLabel(tr("Size")))
{
    setWindowTitle(tr("Record"));
    setMinimumWidth(460);
    for (const auto &[name, size] : {std::pair(tr("Automatic, up to 1920 × 1080"), QSize()), std::pair(QStringLiteral("3840 × 2160"), QSize(3840, 2160)),
                                     std::pair(QStringLiteral("1920 × 1080"), QSize(1920, 1080)), std::pair(QStringLiteral("1280 × 720"), QSize(1280, 720)),
                                     std::pair(QStringLiteral("640 × 480"), QSize(640, 480))})
        m_size->addItem(name, size);
    for (const int rate : {10, 15, 24, 25, 30, 50, 60})
        m_rate->addItem(tr("%1 per second").arg(rate), rate);
    m_rate->setCurrentIndex(m_rate->findData(30));
    m_cursor->setChecked(true);
    m_minimize->setChecked(true);
    m_note->setObjectName(QStringLiteral("hint"));
    m_note->setWordWrap(true);
    m_sound->setSelectionMode(QAbstractItemView::NoSelection);
    m_sound->setMaximumHeight(120);

    auto *form = new QFormLayout;
    form->setSpacing(10);
    form->addRow(tr("Picture"), m_picture);
    form->addRow(m_sizeName, m_size);
    form->addRow(tr("Frame rate"), m_rate);
    form->addRow(QString(), m_cursor);
    form->addRow(QString(), m_minimize);
    form->addRow(tr("Sound"), m_sound);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    m_add = buttons->addButton(tr("Add"), QDialogButtonBox::AcceptRole);
    m_add->setObjectName(QStringLiteral("primary"));
    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(12);
    layout->addLayout(form);
    layout->addWidget(m_note);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_picture, &QComboBox::currentIndexChanged, this, &RecordDialog::update);
    connect(m_sound, &QListWidget::itemChanged, this, &RecordDialog::update);
    look();
}

void RecordDialog::look()
{
    m_picture->addItem(tr("None, only sound"), -1);
    QStringList problems;
    for (const XvDeviceKind kind : {XvDeviceKind::Screen, XvDeviceKind::Camera, XvDeviceKind::Microphone, XvDeviceKind::SystemSound}) {
        std::string problem;
        for (const XvDevice &d : XvDevices(kind, &problem))
            addDevice(d);
        if (!problem.empty())
            problems << QString::fromStdString(problem);
    }
    m_note->setProperty("problems", problems.join(QStringLiteral(". ")));
    if (m_picture->count() > 1)
        m_picture->setCurrentIndex(1);
    update();
}

void RecordDialog::addDevice(const XvDevice &device)
{
    m_devices.push_back(device);
    const int number = int(m_devices.size()) - 1;
    if (device.kind == XvDeviceKind::Screen || device.kind == XvDeviceKind::Camera) {
        m_picture->addItem(nameOf(device), number);
        return;
    }
    auto *item = new QListWidgetItem(nameOf(device), m_sound);
    item->setData(Qt::UserRole, number);
    item->setCheckState(Qt::Unchecked);
}

const XvDevice *RecordDialog::picture() const
{
    const int number = m_picture->currentData().toInt();
    return number >= 0 && number < int(m_devices.size()) ? &m_devices[size_t(number)] : nullptr;
}

void RecordDialog::update()
{
    const XvDevice *d = picture();
    const bool camera = d && d->kind == XvDeviceKind::Camera, screen = d && d->kind == XvDeviceKind::Screen;
    m_size->setVisible(camera);
    m_sizeName->setVisible(camera);
    m_rate->setEnabled(d);
    m_cursor->setVisible(screen);
    m_minimize->setVisible(screen);
    int sounds = 0;
    for (int i = 0; i < m_sound->count(); ++i)
        sounds += m_sound->item(i)->checkState() == Qt::Checked;
    m_add->setEnabled(d || sounds > 0);
    QStringList lines;
    if (sounds > 1)
        lines << tr("Each sound gets its own track in the file. Most players only play the first one.");
    lines << tr("Then choose the format, crop the picture if you like, and press Start. “Stop and save” ends the recording.");
    if (const QString problems = m_note->property("problems").toString(); !problems.isEmpty())
        lines << problems + QLatin1Char('.');
    m_note->setText(lines.join(QStringLiteral("\n\n")));
}

RecordDialog::Choice RecordDialog::choice() const
{
    Choice c;
    XvCaptureSettings s;
    s.frameRate = m_rate->currentData().toInt();
    s.cursor = m_cursor->isChecked();
    s.width = m_size->currentData().toSize().width() > 0 ? m_size->currentData().toSize().width() : 0;
    s.height = m_size->currentData().toSize().height() > 0 ? m_size->currentData().toSize().height() : 0;
    QStringList names;
    if (const XvDevice *d = picture()) {
        c.picture = QString::fromStdString(XvCaptureUrl(*d, s));
        c.minimize = d->kind == XvDeviceKind::Screen && m_minimize->isChecked();
        names << (d->kind == XvDeviceKind::Screen ? tr("Screen") : tr("Camera"));
    }
    for (int i = 0; i < m_sound->count(); ++i)
        if (m_sound->item(i)->checkState() == Qt::Checked) {
            const XvDevice &d = m_devices[size_t(m_sound->item(i)->data(Qt::UserRole).toInt())];
            c.sounds << QString::fromStdString(XvCaptureUrl(d, s));
            names << (d.kind == XvDeviceKind::Microphone ? tr("Microphone") : tr("Computer sound"));
        }
    c.title = names.join(QStringLiteral(" + "));
    return c;
}
