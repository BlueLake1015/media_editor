#pragma once

#include "SourceList.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QSpinBox;

// Crop, size and logo of the chosen file
class EditPanel : public QWidget {
    Q_OBJECT
public:
    explicit EditPanel(QWidget *parent = nullptr);

    void setSource(const Source *source, const XvOutputSettings &output);
    void setCrop(const XvCrop &crop); // from the canvas
    void setLogo(const XvLogo &logo);
    const XvEdit &edit() const { return m_edit; }
    void chooseLogo(const QString &path);

signals:
    void editChanged(const XvEdit &edit);
    void cropAspectChanged(double aspect);
    void cropWanted(); // somebody works with the crop settings
    void resultWanted();
    void applyToAll();

private:
    void show();
    void changed();
    double aspect() const;
    void fitCropToAspect();

    XvEdit m_edit;
    XvOutputSettings m_output;
    XvTrack m_track;
    bool m_updating = false;

    QLabel *m_note;
    QWidget *m_content;
    QComboBox *m_aspect;
    QSpinBox *m_left, *m_top, *m_width, *m_height;
    QComboBox *m_sizes, *m_fit;
    QSpinBox *m_newWidth, *m_newHeight;
    QLineEdit *m_logoPath;
    QPushButton *m_logoRemove;
    QSlider *m_logoWidth, *m_logoOpacity;
    QLabel *m_logoWidthText, *m_logoOpacityText;
    QWidget *m_logoDetails;
};
