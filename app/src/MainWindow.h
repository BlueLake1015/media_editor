#pragma once

#include "JobRunner.h"
#include "MediaLoader.h"
#include "SourceList.h"

#include <QMainWindow>

class EditPanel;
class EncodingPanel;
class PresetPanel;
class PreviewPanel;
class QAction;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSettings;
class QTabWidget;
class TracksPanel;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    enum Mode { Separate, Join, Combine };

    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    void addFiles(const QStringList &paths);
    void addRecording(const QString &picture, const QStringList &sounds, const QString &title, bool minimize);

    // Also used by the tests
    SourceModel *model() const { return m_model; }
    SourceView *list() const { return m_list; }
    PreviewPanel *preview() const { return m_preview; }
    EditPanel *editPanel() const { return m_edit; }
    EncodingPanel *encodingPanel() const { return m_encoding; }
    PresetPanel *presetPanel() const { return m_presets; }
    QTabWidget *tabs() const { return m_tabs; }
    TracksPanel *tracksPanel() const { return m_tracks; }
    JobRunner *runner() const { return m_runner; }
    QPushButton *finishButton() const { return m_finish; }
    void setMode(Mode mode);
    void setOutputFolder(const QString &folder);
    void start();
    std::vector<Task> makeTasks(QString &error, bool createFolders = true);

protected:
    void closeEvent(QCloseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void buildToolBar();
    QWidget *buildBottom();
    void openAddress();
    void onSourceChanged();   // another one was chosen, or it became known
    void onSettingsChanged(const XvOutputSettings &settings);
    void updateActions();
    void showResultMessage(int done, int failed);
    QString outputFor(const Source &source, const QString &suffix, QStringList &taken, bool createFolders, QString &createdFolder) const;
    void load();
    void save() const;
    std::unique_ptr<QSettings> settingsFile() const;

    SourceModel *m_model;
    SourceView *m_list;
    MediaLoader *m_loader;
    PreviewPanel *m_preview;
    PresetPanel *m_presets;
    EncodingPanel *m_encoding;
    EditPanel *m_edit;
    TracksPanel *m_tracks;
    QTabWidget *m_tabs;
    JobRunner *m_runner;

    QAction *m_add, *m_addFolder, *m_open, *m_record, *m_remove, *m_up, *m_down;
    QComboBox *m_mode;
    QLineEdit *m_folder;
    QLabel *m_format, *m_status;
    QProgressBar *m_progress;
    QPushButton *m_start, *m_pause, *m_finish, *m_cancel;
    XvOutputSettings m_output;
    int m_current = 0;
    bool m_minimized = false; // for a recording of the screen
};
