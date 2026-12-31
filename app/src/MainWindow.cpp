#include "MainWindow.h"

#include "EditPanel.h"
#include "EncodingPanel.h"
#include "Icons.h"
#include "PresetPanel.h"
#include "PreviewPanel.h"
#include "RecordDialog.h"
#include "Theme.h"
#include "TracksPanel.h"

#include <XvMedia/XvCapture.h>
#include <XvMedia/XvCatalog.h>
#include <XvMedia/XvMidi.h>
#include <XvMedia/XvRawVideo.h>

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDateTime>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>

#include <algorithm>

static bool isAddress(const QString &url) { return url.contains(QStringLiteral("://")); }

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent), m_model(new SourceModel(this)), m_list(new SourceView(m_model)), m_loader(new MediaLoader(this)), m_preview(new PreviewPanel),
      m_presets(new PresetPanel), m_encoding(new EncodingPanel), m_edit(new EditPanel), m_tracks(new TracksPanel), m_tabs(new QTabWidget),
      m_runner(new JobRunner(this)), m_mode(new QComboBox), m_folder(new QLineEdit), m_format(new QLabel), m_status(new QLabel), m_progress(new QProgressBar),
      m_start(new QPushButton(tr("Start"))), m_pause(new QPushButton(tr("Pause"))), m_finish(new QPushButton(tr("Stop and save"))), m_cancel(new QPushButton(tr("Cancel")))
{
    setWindowTitle(QStringLiteral("XvMediaEditor"));
    setAcceptDrops(true);
    buildToolBar();

    m_tabs->setDocumentMode(true);
    m_tabs->addTab(m_presets, tr("Format"));
    m_tabs->addTab(m_encoding, tr("Encoding"));
    m_tabs->addTab(m_edit, tr("Edit"));
    m_tabs->addTab(m_tracks, tr("Tracks"));
    m_tabs->setMinimumWidth(330);

    auto *splitter = new QSplitter(Qt::Horizontal);
    splitter->setHandleWidth(3);
    splitter->addWidget(m_list);
    splitter->addWidget(m_preview);
    splitter->addWidget(m_tabs);
    splitter->setStretchFactor(1, 1);
    splitter->setCollapsible(1, false);
    splitter->setSizes({300, 640, 360});
    splitter->setObjectName(QStringLiteral("splitter"));

    auto *central = new QWidget;
    auto *layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(splitter, 1);
    layout->addWidget(buildBottom());
    setCentralWidget(central);

    // Sources
    connect(m_model, &SourceModel::filesDropped, this, &MainWindow::addFiles);
    for (auto signal : {&QAbstractItemModel::rowsRemoved, &QAbstractItemModel::rowsInserted})
        connect(m_model, signal, this, &MainWindow::updateActions);
    connect(m_model, &QAbstractItemModel::rowsMoved, this, &MainWindow::updateActions);
    connect(m_list->selectionModel(), &QItemSelectionModel::selectionChanged, this, &MainWindow::updateActions);
    connect(m_list, &SourceView::currentSourceChanged, this, [this](int id) {
        m_current = id;
        onSourceChanged();
    });
    connect(m_list, &SourceView::removeRequested, m_remove, &QAction::trigger);
    connect(m_list, &SourceView::openRequested, this, [this](int id) {
        if (const Source *s = m_model->find(id); s && !s->output.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(s->output));
    });
    connect(m_loader, &MediaLoader::loaded, this, [this](int id, const XvMediaInfo &info, const QImage &thumbnail) {
        const Source *known = m_model->find(id);
        if (!known || (known->raw.isSet() && info.url != known->address().toStdString())) // it was changed in the meantime
            return;
        const bool first = known->state == Source::State::Reading;
        m_model->change(id, [&](Source &s) {
            if (first) {
                s.info = info;
                s.raw = info.raw.value_or(XvRawVideo());
                s.state = Source::State::Ready;
            }
            if (!thumbnail.isNull())
                s.thumbnail = thumbnail;
        });
        if (first && id == m_current)
            onSourceChanged();
        updateActions();
    });
    connect(m_loader, &MediaLoader::failed, this, [this](int id, const QString &url, const QString &error) {
        const Source *known = m_model->find(id);
        if (!known || url != known->address())
            return;
        const bool ask = known->isRaw() && !known->raw.isSet();
        m_model->change(id, [&](Source &s) {
            s.state = Source::State::Unreadable;
            s.message = ask ? tr("The size of the pictures is not known. Enter it in the tab “Tracks”.") : error;
        });
        if (id == m_current) {
            if (ask)
                m_tabs->setCurrentWidget(m_tracks);
            onSourceChanged();
        }
        updateActions();
    });
    connect(m_loader, &MediaLoader::isList, this, [this](int id, const std::vector<XvEntry> &entries) {
        const int row = m_model->rowOf(id);
        if (row < 0)
            return;
        const QString list = m_model->sources()[row].title;
        const bool chosen = id == m_current;
        m_model->remove({row});
        int at = row;
        for (const XvEntry &e : entries) {
            const QString url = QString::fromStdString(e.url);
            const QString title = isAddress(url) ? list + QStringLiteral(" · ") + QString::fromStdString(e.title) : QFileInfo(url).fileName();
            m_loader->load(m_model->add(url, title, at++), url);
        }
        if (chosen)
            m_list->setCurrentIndex(m_model->index(row));
    });

    // Settings and edits
    connect(m_presets, &PresetPanel::chosen, this, [this](const XvOutputSettings &s) {
        m_encoding->setSettings(s);
        onSettingsChanged(s);
    });
    connect(m_encoding, &EncodingPanel::changed, this, [this](const XvOutputSettings &s) {
        m_presets->setSettings(s);
        onSettingsChanged(s);
    });
    const auto applyEdit = [this](const XvEdit &edit) {
        m_model->change(m_current, [&](Source &s) { s.edit = edit; });
        m_preview->setSource(m_model->find(m_current), m_output);
    };
    connect(m_edit, &EditPanel::editChanged, this, applyEdit);
    connect(m_preview, &PreviewPanel::cropChanged, m_edit, &EditPanel::setCrop);
    connect(m_preview, &PreviewPanel::logoChanged, m_edit, &EditPanel::setLogo);
    connect(m_edit, &EditPanel::cropAspectChanged, m_preview, &PreviewPanel::setCropAspect);
    connect(m_edit, &EditPanel::cropWanted, this, [this] { m_preview->setMode(PreviewPanel::Crop); });
    connect(m_edit, &EditPanel::resultWanted, this, [this] { m_preview->setMode(PreviewPanel::Result); });
    connect(m_edit, &EditPanel::applyToAll, this, [this] {
        const Source *from = m_model->find(m_current);
        if (!from)
            return;
        const XvEdit edit = from->edit;
        const XvTrack video = from->video() ? *from->video() : XvTrack();
        int differ = 0;
        for (const Source &s : QList<Source>(m_model->sources())) {
            const XvTrack *v = s.video();
            if (!v)
                continue;
            // A crop in pixels only suits videos of the same size
            const bool same = v->width == video.width && v->height == video.height;
            differ += !same && edit.crop.isSet();
            m_model->change(s.id, [&](Source &x) {
                const XvCrop crop = x.edit.crop;
                x.edit = edit;
                if (!same)
                    x.edit.crop = crop;
            });
        }
        m_status->setText(differ ? tr("%n file(s) have another size and keep their own crop.", nullptr, differ) : tr("All files have the same edits now."));
    });
    connect(m_tracks, &TracksPanel::tracksChanged, this, [this](const std::vector<int> &tracks) {
        m_model->change(m_current, [&](Source &s) { s.tracks = tracks; });
        if (tracks.empty()) // nothing was left: shows what is used now
            m_tracks->setSource(m_model->find(m_current));
    });
    connect(m_tracks, &TracksPanel::soundFontChosen, this, [this](const QString &path) {
        m_preview->stopPlaying(); // is heard from the next time on
        settingsFile()->setValue(QStringLiteral("soundFont"), path);
    });
    connect(m_tracks, &TracksPanel::encodingChanged, this, [this](const QString &encoding, bool everywhere) {
        for (const Source &s : QList<Source>(m_model->sources()))
            if (everywhere || s.id == m_current)
                m_model->change(s.id, [&](Source &x) { x.textEncoding = encoding; });
        if (everywhere)
            m_status->setText(tr("The subtitles of all files are read in this encoding now."));
    });

    connect(m_tracks, &TracksPanel::rawVideoChanged, this, [this](const XvRawVideo &video, bool everywhere) {
        for (const Source &s : QList<Source>(m_model->sources())) {
            if (!s.isRaw() || (!everywhere && s.id != m_current) || (s.raw == video && s.state != Source::State::Unreadable))
                continue;
            m_model->change(s.id, [&](Source &x) {
                if (x.raw.width != video.width || x.raw.height != video.height)
                    x.edit.crop = {}; // was for another picture
                x.raw = video;
                x.state = Source::State::Reading;
                x.message.clear();
                x.thumbnail = {};
            });
            m_loader->load(s.id, m_model->find(s.id)->address());
        }
        if (everywhere)
            m_status->setText(tr("All raw videos are read like this now."));
        onSourceChanged();
        updateActions();
    });

    // Conversion
    connect(m_runner, &JobRunner::taskStarted, this, [this](const QList<int> &ids) {
        for (const int id : ids)
            m_model->change(id, [](Source &s) {
                s.state = Source::State::Running;
                s.progress = 0;
            });
    });
    connect(m_runner, &JobRunner::taskPicture, this, [this](const QList<int> &ids, const QImage &image) { m_preview->showRecorded(ids.first(), image); });
    connect(m_preview, &PreviewPanel::pictureShown, this, [this](int id, const QImage &image) {
        const Source *s = m_model->find(id);
        if (s && s->thumbnail.isNull())
            m_model->change(id, [&](Source &x) { x.thumbnail = image.scaled(176, 100, Qt::KeepAspectRatio, Qt::SmoothTransformation); });
    });
    connect(m_runner, &JobRunner::taskProgress, this, [this](const QList<int> &ids, double fraction) {
        for (const int id : ids)
            m_model->change(id, [&](Source &s) { s.progress = fraction; });
    });
    connect(m_runner, &JobRunner::taskFinished, this, [this](const QList<int> &ids, XvResult result, const QString &message, const QString &file) {
        for (const int id : ids)
            m_model->change(id, [&](Source &s) {
                s.state = result == XvResult::Done ? Source::State::Done : result == XvResult::Failed ? Source::State::Failed : Source::State::Cancelled;
                s.message = message;
                s.output = file;
            });
    });
    connect(m_runner, &JobRunner::progress, this, [this](double fraction, const QString &text) {
        m_progress->setRange(0, fraction < 0 ? 0 : 1000);
        m_progress->setValue(int(fraction * 1000));
        m_finish->setEnabled(m_runner->canFinish());
        m_status->setText(text);
    });
    connect(m_runner, &JobRunner::finished, this, &MainWindow::showResultMessage);

    load();
    onSourceChanged();
    updateActions();
}

MainWindow::~MainWindow() = default;

void MainWindow::buildToolBar()
{
    QToolBar *bar = addToolBar(tr("Files"));
    bar->setObjectName(QStringLiteral("files"));
    bar->setMovable(false);
    bar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    bar->setIconSize({18, 18});
    bar->setContextMenuPolicy(Qt::PreventContextMenu);
    bar->setStyleSheet(QStringLiteral("QToolBar { border: 0; border-bottom: 1px solid #2a2d33; padding: 6px 8px; spacing: 6px; }"));
    m_add = bar->addAction(icon(Icon::Add), tr("Add files"));
    m_add->setShortcut(QKeySequence::Open);
    m_addFolder = bar->addAction(icon(Icon::Folder), tr("Add folder or disc"));
    m_open = bar->addAction(icon(Icon::Disc), tr("Open address"));
    m_open->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_L));
    m_record = bar->addAction(icon(Icon::Record), tr("Record"));
    m_record->setToolTip(tr("Record the screen, a camera or a microphone"));
    m_record->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_R));
    bar->addSeparator();
    m_remove = bar->addAction(icon(Icon::Remove), tr("Remove"));
    m_up = bar->addAction(icon(Icon::Up), tr("Up"));
    m_down = bar->addAction(icon(Icon::Down), tr("Down"));
    m_up->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Up));
    m_down->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Down));
    auto *space = new QWidget;
    space->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    bar->addWidget(space);
    QAction *about = bar->addAction(tr("About"));

    connect(m_add, &QAction::triggered, this, [this] {
        const QString last = settingsFile()->value(QStringLiteral("lastFolder")).toString();
        const QStringList files = QFileDialog::getOpenFileNames(this, tr("Add files"), last, mediaFilter());
        if (files.isEmpty())
            return;
        settingsFile()->setValue(QStringLiteral("lastFolder"), QFileInfo(files.first()).absolutePath());
        addFiles(files);
    });
    connect(m_record, &QAction::triggered, this, [this] {
        RecordDialog dialog(this);
        if (dialog.exec() != QDialog::Accepted)
            return;
        const RecordDialog::Choice c = dialog.choice();
        addRecording(c.picture, c.sounds, c.title, c.minimize);
    });
    connect(m_addFolder, &QAction::triggered, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, tr("Add folder or disc"), settingsFile()->value(QStringLiteral("lastFolder")).toString());
        if (!dir.isEmpty())
            addFiles({dir});
    });
    connect(m_open, &QAction::triggered, this, &MainWindow::openAddress);
    connect(m_remove, &QAction::triggered, this, [this] {
        const QList<int> rows = m_list->selectedRows();
        if (rows.isEmpty() || m_runner->isRunning())
            return;
        m_model->remove(rows);
        if (m_model->rowCount() > 0)
            m_list->setCurrentIndex(m_model->index(std::min(rows.first(), m_model->rowCount() - 1)));
    });
    for (const auto &[action, step] : {std::pair(m_up, -1), std::pair(m_down, 1)})
        connect(action, &QAction::triggered, this, [this, step = step] {
            const QList<int> rows = m_list->selectedRows();
            if (rows.size() == 1)
                m_model->move(rows.first(), rows.first() + step);
        });
    connect(about, &QAction::triggered, this, [this] {
        QMessageBox::about(this, tr("About XvMediaEditor"),
                           tr("<h3>XvMediaEditor %1</h3><p>Edits, converts and merges video and audio files.</p><p>Based on XvMedia with %2 and Qt %3.</p>")
                               .arg(QApplication::applicationVersion(), QString::fromStdString(XvCatalog::versions()), QString::fromLatin1(qVersion())));
    });
}

QWidget *MainWindow::buildBottom()
{
    m_mode->addItem(tr("Convert each file"), Separate);
    m_mode->addItem(tr("Join all, one after another"), Join);
    m_mode->addItem(tr("Combine tracks into one file"), Combine);
    m_mode->setItemData(2, tr("For example the video of one file with the sound or the subtitles of others. The tab “Tracks” chooses what is used of each."), Qt::ToolTipRole);
    m_folder->setPlaceholderText(tr("Same folder as the source"));
    m_folder->setClearButtonEnabled(true);
    auto *browse = new QToolButton;
    browse->setIcon(icon(Icon::Folder));
    browse->setToolTip(tr("Choose the folder for the results"));
    m_start->setObjectName(QStringLiteral("primary"));
    m_finish->setToolTip(tr("Ends the current file here and keeps what has been converted so far. This is how live streams are recorded."));
    m_cancel->setToolTip(tr("Stops everything and deletes the unfinished file"));
    m_progress->setTextVisible(false);
    m_progress->setRange(0, 1000);
    m_progress->setFixedHeight(6);
    m_status->setObjectName(QStringLiteral("hint"));
    m_format->setObjectName(QStringLiteral("heading"));

    auto *first = new QHBoxLayout;
    first->setSpacing(8);
    first->addWidget(m_mode);
    first->addWidget(new QLabel(tr("to")));
    first->addWidget(m_format);
    first->addSpacing(12);
    first->addWidget(new QLabel(tr("Save in")));
    first->addWidget(m_folder, 1);
    first->addWidget(browse);
    first->addSpacing(12);
    first->addWidget(m_pause);
    first->addWidget(m_finish);
    first->addWidget(m_cancel);
    first->addWidget(m_start);
    auto *second = new QHBoxLayout;
    second->setSpacing(12);
    second->addWidget(m_progress, 1);
    second->addWidget(m_status);
    auto *box = new QWidget;
    box->setObjectName(QStringLiteral("bottom"));
    box->setStyleSheet(QStringLiteral("#bottom { background: #202227; border-top: 1px solid #2f333a; }"));
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(12, 10, 12, 10);
    layout->setSpacing(8);
    layout->addLayout(first);
    layout->addLayout(second);

    connect(m_mode, &QComboBox::currentIndexChanged, this, &MainWindow::updateActions);
    connect(browse, &QToolButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, tr("Folder for the results"), m_folder->text());
        if (!dir.isEmpty())
            m_folder->setText(QDir::toNativeSeparators(dir));
    });
    connect(m_start, &QPushButton::clicked, this, &MainWindow::start);
    connect(m_pause, &QPushButton::clicked, this, [this] {
        m_runner->setPaused(!m_runner->isPaused());
        m_status->setText(m_runner->isPaused() ? tr("Paused") : QString());
        updateActions();
    });
    connect(m_finish, &QPushButton::clicked, this, [this] {
        m_status->setText(tr("Saving…"));
        m_runner->finish();
        updateActions();
    });
    connect(m_cancel, &QPushButton::clicked, this, [this] {
        m_status->setText(tr("Cancelling…"));
        m_runner->cancel();
    });
    return box;
}

void MainWindow::addFiles(const QStringList &paths)
{
    if (m_runner->isRunning())
        return;
    const int before = m_model->rowCount();
    for (const QString &path : mediaFiles(paths))
        m_loader->load(m_model->add(path, isAddress(path) ? path : QFileInfo(path).fileName()), path);
    if (m_model->rowCount() > before && m_current == 0)
        m_list->setCurrentIndex(m_model->index(before));
    if (m_model->rowCount() == before && !paths.isEmpty())
        m_status->setText(tr("There are no media files in this folder."));
}

// A device is a file like any other, only that it has no end
void MainWindow::addRecording(const QString &picture, const QStringList &sounds, const QString &title, bool minimize)
{
    if (m_runner->isRunning() || (picture.isEmpty() && sounds.isEmpty()))
        return;
    const QString first = picture.isEmpty() ? sounds.first() : picture;
    const int row = m_model->rowCount();
    const int id = m_model->add(first, title);
    m_model->change(id, [&](Source &s) {
        s.sounds = picture.isEmpty() ? sounds.mid(1) : sounds;
        s.minimize = minimize;
    });
    m_loader->load(id, first);
    m_list->setCurrentIndex(m_model->index(row));
}

void MainWindow::openAddress()
{
    bool ok = false;
    const QString address = QInputDialog::getText(this, tr("Open address"),
                                                  tr("Address of a stream, a file on a server or a disc, for example\nhttps://…, rtsp://…, smb://…, ftp://…, dvdsimple:///dev/sr0, cdda:///dev/sr0"),
                                                  QLineEdit::Normal, {}, &ok).trimmed();
    if (ok && !address.isEmpty())
        addFiles({address});
}

void MainWindow::onSourceChanged()
{
    const Source *s = m_model->find(m_current);
    m_preview->setSource(s, m_output);
    m_edit->setSource(s, m_output);
    m_tracks->setSource(s);
}

void MainWindow::onSettingsChanged(const XvOutputSettings &settings)
{
    m_output = settings;
    m_format->setText(m_presets->currentName());
    const Source *s = m_model->find(m_current);
    m_preview->setSource(s, m_output);
    m_edit->setSource(s, m_output);
    updateActions();
}

void MainWindow::updateActions()
{
    const bool running = m_runner->isRunning();
    const QList<int> rows = m_list->selectedRows();
    const auto &sources = m_model->sources();
    const auto readable = std::count_if(sources.begin(), sources.end(), [](const Source &s) { return s.isReadable(); });
    const bool reading = std::any_of(sources.begin(), sources.end(), [](const Source &s) { return s.state == Source::State::Reading; });
    m_add->setEnabled(!running);
    m_addFolder->setEnabled(!running);
    m_open->setEnabled(!running);
    m_record->setEnabled(!running);
    m_remove->setEnabled(!running && !rows.isEmpty());
    m_up->setEnabled(!running && rows.size() == 1 && rows.first() > 0);
    m_down->setEnabled(!running && rows.size() == 1 && rows.first() < m_model->rowCount() - 1);
    m_start->setEnabled(!running && !reading && readable >= (m_mode->currentData().toInt() == Separate ? 1 : 2));
    m_start->setToolTip(m_start->isEnabled() || running ? QString() : m_mode->currentData().toInt() == Separate ? tr("Add files first") : tr("At least two files are needed"));
    m_pause->setVisible(running);
    m_pause->setText(m_runner->isPaused() ? tr("Go on") : tr("Pause"));
    m_finish->setVisible(running);
    m_finish->setEnabled(m_runner->canFinish());
    m_cancel->setVisible(running);
    m_start->setVisible(!running);
    m_mode->setEnabled(!running);
    m_tabs->setEnabled(!running);
    m_preview->canvas()->setEnabled(!running);
}

void MainWindow::setMode(Mode mode)
{
    m_mode->setCurrentIndex(m_mode->findData(mode));
}

void MainWindow::setOutputFolder(const QString &folder)
{
    m_folder->setText(folder);
}

// A name that neither exists nor is used by another task
QString MainWindow::outputFor(const Source &source, const QString &suffix, QStringList &taken, bool createFolders, QString &createdFolder) const
{
    const bool address = isAddress(source.url), device = XvIsCapture(source.url.toStdString());
    QString folder = QDir::fromNativeSeparators(m_folder->text().trimmed());
    if (folder.isEmpty())
        folder = address ? QStandardPaths::writableLocation(QStandardPaths::MoviesLocation) : QFileInfo(source.url).absolutePath();
    QString base = address ? source.title : QFileInfo(source.url).completeBaseName();
    if (device) {
        base = tr("Recording %1").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH-mm-ss")));
    } else if (address) {
        base = base.section(QStringLiteral(" · "), -1); // the name inside of an archive
        if (base.contains(QLatin1Char('/')))
            base = QUrl(base).fileName();
        if (const qsizetype dot = base.lastIndexOf(QLatin1Char('.')); dot > 0)
            base.truncate(dot);
    }
    for (const QChar c : QStringLiteral("/\\:*?\"<>|"))
        base.replace(c, QLatin1Char('_'));
    if (base.trimmed().isEmpty())
        base = QStringLiteral("media");
    base += suffix;
    if (m_output.container == "yuv" && source.video()) { // nothing else would tell what is in it
        XvOutputSettings output = m_output;
        if (output.video.encoder == XvCopy)
            output.video.encoder = "rawvideo";
        const bool copy = m_output.video.encoder == XvCopy && source.info.raw;
        base += QLatin1Char('_') + QString::fromStdString(XvRawVideoName(copy ? *source.info.raw : XvRawResult(*source.video(), source.edit, output)));
    }

    const QString extension = QString::fromStdString(XvCatalog::extension(m_output));
    // These consist of many files and get their own folder
    const bool many = m_output.container == "hls" || m_output.container == "dash" || m_output.container == "images";
    for (int i = 0;; ++i) {
        const QString name = i == 0 ? base : QStringLiteral("%1 (%2)").arg(base).arg(i);
        const QString path = folder + QLatin1Char('/') + name + (many ? QString() : QLatin1Char('.') + extension);
        if (QFileInfo::exists(path) || taken.contains(path, Qt::CaseInsensitive))
            continue;
        taken << path;
        if (!many)
            return path;
        if (createFolders && QDir().mkpath(path))
            createdFolder = path;
        return path + QLatin1Char('/') + (m_output.container == "images" ? base : QStringLiteral("index")) + QLatin1Char('.') + extension;
    }
}

std::vector<Task> MainWindow::makeTasks(QString &error, bool createFolders)
{
    std::vector<Task> tasks;
    QStringList taken;
    const int mode = m_mode->currentData().toInt();
    const auto inputOf = [](const Source &s) {
        XvInput input;
        input.url = s.address().toStdString();
        input.backend = s.info.backend; // finding out again would only take time
        input.edit = s.edit;
        input.tracks = s.tracks;
        input.textEncoding = s.textEncoding.toStdString();
        return input;
    };
    if (const QString folder = m_folder->text().trimmed(); !folder.isEmpty() && !QDir().mkpath(folder)) {
        error = tr("The folder %1 cannot be created.").arg(folder);
        return {};
    }
    for (const Source &s : m_model->sources()) {
        if (!s.isReadable())
            continue;
        if (mode == Separate || tasks.empty()) {
            Task t;
            t.job.output = m_output;
            t.job.merge = mode == Combine ? XvMerge::Combine : XvMerge::Join;
            t.job.outputPath = outputFor(s, mode == Join ? tr(" joined") : mode == Combine ? tr(" combined") : QString(), taken, createFolders, t.createdFolder).toStdString();
            tasks.push_back(std::move(t));
        }
        Task &t = tasks.back();
        t.sources << s.id;
        t.job.inputs.push_back(inputOf(s));
        for (const QString &sound : s.sounds) {
            XvInput input;
            input.url = sound.toStdString();
            t.job.inputs.push_back(input);
            t.job.merge = XvMerge::Combine;
        }
        t.live = t.live || s.info.live;
        if (t.live && mode == Join) {
            error = tr("Recordings cannot be joined with something else. Choose “Convert each file” and join the files afterwards.");
            return {};
        }
        t.duration += s.info.duration;
    }
    return tasks;
}

void MainWindow::start()
{
    if (m_runner->isRunning())
        return;
    QString error;
    std::vector<Task> tasks = makeTasks(error);
    if (!error.isEmpty()) {
        QMessageBox::warning(this, tr("Start"), error);
        return;
    }
    if (tasks.empty())
        return;
    for (const Task &t : tasks)
        for (const int id : t.sources)
            m_model->change(id, [](Source &s) {
                s.state = Source::State::Waiting;
                s.message.clear();
                s.output.clear();
            });
    m_progress->setValue(0);
    m_status->setText(tr("Starting…"));
    save();
    if (std::any_of(tasks.begin(), tasks.end(), [](const Task &t) { return t.live; })) {
        m_preview->setRecording(true);
        const auto &sources = m_model->sources();
        if (std::any_of(sources.begin(), sources.end(), [](const Source &s) { return s.minimize && s.state == Source::State::Waiting; })) {
            m_minimized = true;
            showMinimized();
        }
    }
    m_runner->start(std::move(tasks));
    updateActions();
}

void MainWindow::showResultMessage(int done, int failed)
{
    m_preview->setRecording(false);
    if (m_minimized) {
        m_minimized = false;
        showNormal();
        activateWindow();
    }
    m_progress->setRange(0, 1000);
    m_progress->setValue(done > 0 && failed == 0 ? 1000 : 0);
    QStringList parts;
    if (done > 0)
        parts << tr("%n file(s) finished", nullptr, done);
    if (failed > 0)
        parts << tr("%n failed", nullptr, failed);
    m_status->setText(parts.isEmpty() ? tr("Cancelled") : parts.join(QStringLiteral(", ")));
    updateActions();
    QApplication::alert(this);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_runner->isRunning()
        && QMessageBox::question(this, tr("Quit"), tr("Files are still being converted. Cancel and quit?")) != QMessageBox::Yes) {
        event->ignore();
        return;
    }
    save();
    event->accept();
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls() && !m_runner->isRunning())
        event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *event)
{
    event->acceptProposedAction();
    addFiles(droppedUrls(event->mimeData()));
}

std::unique_ptr<QSettings> MainWindow::settingsFile() const
{
    return std::make_unique<QSettings>(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini"), QSettings::IniFormat);
}

void MainWindow::load()
{
    const std::unique_ptr<QSettings> s = settingsFile();
    if (!restoreGeometry(s->value(QStringLiteral("geometry")).toByteArray()))
        resize(1320, 780);
    if (auto *splitter = findChild<QSplitter *>(QStringLiteral("splitter")))
        splitter->restoreState(s->value(QStringLiteral("splitter")).toByteArray());
    m_folder->setText(s->value(QStringLiteral("folder")).toString());
    XvSetSoundFont(s->value(QStringLiteral("soundFont")).toString().toStdString());
    m_presets->choose(QStringLiteral("mp4-h264"));
    m_presets->choose(s->value(QStringLiteral("preset")).toString());
    const QJsonObject changed = QJsonDocument::fromJson(s->value(QStringLiteral("settings")).toByteArray()).object();
    if (!changed.isEmpty()) {
        const XvOutputSettings settings = fromJson(changed);
        if (XvCatalog::container(settings.container)) {
            m_encoding->setSettings(settings);
            m_presets->setSettings(settings);
            onSettingsChanged(settings);
        }
    }
}

void MainWindow::save() const
{
    const std::unique_ptr<QSettings> s = settingsFile();
    s->setValue(QStringLiteral("geometry"), saveGeometry());
    if (const auto *splitter = findChild<QSplitter *>(QStringLiteral("splitter")))
        s->setValue(QStringLiteral("splitter"), splitter->saveState());
    s->setValue(QStringLiteral("folder"), m_folder->text());
    s->setValue(QStringLiteral("preset"), m_presets->current());
    s->setValue(QStringLiteral("settings"), QJsonDocument(toJson(m_output)).toJson(QJsonDocument::Compact));
}
