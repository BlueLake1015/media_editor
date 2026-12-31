#pragma once

#include <XvMedia/XvCapture.h>

#include <QDialog>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;

// Chooses a screen or a camera, and microphones or the sound of the computer, that are recorded together
class RecordDialog : public QDialog {
    Q_OBJECT
public:
    explicit RecordDialog(QWidget *parent = nullptr);

    struct Choice {
        QString picture;    // address, empty: only sound
        QStringList sounds; // addresses
        QString title;
        bool minimize = false; // the window of the program would be in the way
    };
    Choice choice() const;

    // Also used by the tests
    void addDevice(const XvDevice &device);
    QComboBox *pictures() const { return m_picture; }
    QListWidget *sounds() const { return m_sound; }

private:
    void look(); // which devices are there
    void update();
    const XvDevice *picture() const;

    std::vector<XvDevice> m_devices; // the data of the entries is the number in here
    QComboBox *m_picture, *m_size, *m_rate;
    QListWidget *m_sound;
    QCheckBox *m_cursor, *m_minimize;
    QLabel *m_note, *m_sizeName;
    QPushButton *m_add;
};
