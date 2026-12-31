// Works with the real window. XV_TEST_MEDIA is the directory with the clips; with XV_SCREENSHOTS
// pictures of the window are saved there.
#include "EditPanel.h"
#include "EncodingPanel.h"
#include "MainWindow.h"
#include "PresetPanel.h"
#include "PreviewPanel.h"
#include "RecordDialog.h"
#include "SettingsStore.h"
#include "Theme.h"
#include "TracksPanel.h"

#include <XvMedia/XvCatalog.h>
#include <XvMedia/XvMidi.h>
#include <XvMedia/XvPreview.h>
#include <XvMedia/XvRawVideo.h>
#include <XvMedia/XvTranscoder.h>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QPushButton>
#include <QSignalSpy>
#include <QSlider>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
#include <QTimer>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>
#include <QtTest>

class TestApp : public QObject {
    Q_OBJECT

    QString m_media;
    QTemporaryDir m_out;
    std::unique_ptr<MainWindow> m_window;

    QString clip(const QString &name) const { return m_media + QLatin1Char('/') + name; }
    void shot(const QString &name)
    {
        const QString dir = qEnvironmentVariable("XV_SCREENSHOTS");
        if (dir.isEmpty())
            return;
        QTest::qWait(400);
        m_window->grab().save(dir + QLatin1Char('/') + name + QStringLiteral(".png"));
    }
    void add(const QStringList &names)
    {
        QStringList files;
        for (const QString &n : names)
            files << clip(n);
        m_window->addFiles(files);
        QTRY_VERIFY_WITH_TIMEOUT(std::none_of(m_window->model()->sources().begin(), m_window->model()->sources().end(),
                                              [](const Source &s) { return s.state == Source::State::Reading; }), 20000);
    }
    const Source &source(int row) const { return m_window->model()->sources()[row]; }
    void choose(int row) { m_window->list()->setCurrentIndex(m_window->model()->index(row)); }
    void convert()
    {
        QSignalSpy finished(m_window->runner(), &JobRunner::finished);
        m_window->start();
        QTRY_VERIFY_WITH_TIMEOUT(finished.size() == 1, 60000);
    }
    XvMediaInfo result(int row) const
    {
        XvMediaInfo info;
        std::string error;
        if (!XvProbe(source(row).output.toStdString(), info, error))
            qWarning("%s: %s", qPrintable(source(row).output), error.c_str());
        return info;
    }
    // Where a point of the source (0 to 1) is in the canvas
    QPoint at(double x, double y) const
    {
        const PreviewCanvas *c = m_window->preview()->canvas();
        const QRectF room = QRectF(c->rect()).adjusted(12, 12, -12, -12);
        QRectF area(QPointF(), QSizeF(m_window->preview()->picture().size()).scaled(room.size(), Qt::KeepAspectRatio));
        area.moveCenter(room.center());
        return (area.topLeft() + QPointF(area.width() * x, area.height() * y)).toPoint();
    }
    void drag(QPoint from, QPoint to)
    {
        QWidget *c = m_window->preview()->canvas();
        const auto send = [&](QEvent::Type type, QPoint p, Qt::MouseButton button, Qt::MouseButtons buttons) {
            QMouseEvent e(type, p, c->mapToGlobal(p), button, buttons, Qt::NoModifier);
            QApplication::sendEvent(c, &e);
        };
        send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 5; ++i)
            send(QEvent::MouseMove, from + (to - from) * i / 5, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        qputenv("XV_AUDIO_OUTPUT", "adummy"); // also works without a sound card
        QCoreApplication::setApplicationName(QStringLiteral("XvMediaEditorTest-%1").arg(QCoreApplication::applicationPid()));
        Theme::apply(*qApp);
        m_media = qEnvironmentVariable("XV_TEST_MEDIA");
        QVERIFY2(QFile::exists(clip(QStringLiteral("a.mp4"))), "XV_TEST_MEDIA");
    }
    void init()
    {
        m_window = std::make_unique<MainWindow>();
        m_window->resize(1320, 780);
        m_window->show();
        m_window->setOutputFolder(m_out.path());
        m_window->setMode(MainWindow::Separate);
        m_window->presetPanel()->choose(QStringLiteral("mp4-h264"));
    }
    void cleanup() { m_window.reset(); }
    void cleanupTestCase() { QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).removeRecursively(); }

    void loading()
    {
        add({QStringLiteral("long.mp4"), QStringLiteral("cover.mp3"), QStringLiteral("broken.mp4"), QStringLiteral("text.srt")});
        QCOMPARE(m_window->model()->rowCount(), 4);
        QCOMPARE(source(0).state, Source::State::Ready);
        QCOMPARE(source(1).state, Source::State::Ready);
        QCOMPARE(source(2).state, Source::State::Unreadable);
        QVERIFY(!source(2).message.isEmpty());
        QCOMPARE(source(3).state, Source::State::Ready);
        QTRY_VERIFY(!source(0).thumbnail.isNull() && !source(1).thumbnail.isNull());
        QCOMPARE(m_window->list()->currentId(), source(0).id);
        QTRY_COMPARE_WITH_TIMEOUT(m_window->preview()->picture().size(), QSize(1280, 720), 10000);
        shot(QStringLiteral("format"));
        // Order and removal
        m_window->model()->move(0, 3);
        QCOMPARE(source(3).title, QStringLiteral("long.mp4"));
        choose(0);
        QTest::keyClick(m_window->list(), Qt::Key_Delete);
        QCOMPARE(m_window->model()->rowCount(), 3);
    }

    void archive()
    {
        add({QStringLiteral("a.mp4"), QStringLiteral("archive.zip")});
        QTRY_COMPARE(m_window->model()->rowCount(), 3);
        QTRY_VERIFY(source(1).state == Source::State::Ready && source(2).state == Source::State::Ready);
        QCOMPARE(source(2).title, QStringLiteral("archive.zip · b.mp4"));
        QCOMPARE(source(1).info.backend, XvBackend::LibVlc);
        convert();
        QCOMPARE(source(2).state, Source::State::Done);
        QCOMPARE(QFileInfo(source(2).output).fileName(), QStringLiteral("b.mp4"));
        QVERIFY(qAbs(result(2).duration - 2) < 0.2);
    }

    void crop()
    {
        add({QStringLiteral("long.mp4")});
        m_window->tabs()->setCurrentWidget(m_window->editPanel());
        m_window->preview()->setMode(PreviewPanel::Crop);
        QTRY_VERIFY(!m_window->preview()->picture().isNull());
        QTest::qWait(200);
        // A new frame, then its right side, then all of it
        drag(at(0.25, 0.25), at(0.75, 0.75));
        XvCrop c = source(0).edit.crop;
        QVERIFY2(qAbs(c.x - 320) <= 6 && qAbs(c.y - 180) <= 6 && qAbs(c.width - 640) <= 8 && qAbs(c.height - 360) <= 8,
                 qPrintable(QStringLiteral("%1 %2 %3 %4").arg(c.x).arg(c.y).arg(c.width).arg(c.height)));
        QVERIFY(c.x % 2 == 0 && c.width % 2 == 0);
        drag(at(0.75, 0.5), at(0.9, 0.5));
        QVERIFY(qAbs(source(0).edit.crop.width - 832) <= 8 && source(0).edit.crop.x == c.x);
        drag(at(0.5, 0.4), at(0.1, 0.4));
        QCOMPARE(source(0).edit.crop.x, 0); // stops at the border
        QVERIFY(qAbs(source(0).edit.crop.width - 832) <= 8);
        shot(QStringLiteral("crop"));
        // With a fixed shape
        auto *shape = m_window->editPanel()->findChildren<QComboBox *>().first();
        shape->setCurrentIndex(shape->findText(QStringLiteral("1:1 (square)")));
        emit shape->activated(shape->currentIndex());
        c = source(0).edit.crop;
        QVERIFY2(qAbs(c.width - c.height) <= 2, qPrintable(QStringLiteral("%1 × %2").arg(c.width).arg(c.height)));
        drag(at(double(c.x + c.width) / 1280, double(c.y + c.height) / 720), at(0.95, 0.95));
        QVERIFY(qAbs(source(0).edit.crop.width - source(0).edit.crop.height) <= 2 && source(0).edit.crop.width > c.width);
        c = source(0).edit.crop;
        m_window->preview()->setMode(PreviewPanel::Result);
        QTRY_COMPARE_WITH_TIMEOUT(m_window->preview()->picture().size(), QSize(c.width, c.height), 10000);
    }

    void editAndConvert()
    {
        add({QStringLiteral("a.mp4"), QStringLiteral("b.mp4")});
        m_window->tabs()->setCurrentWidget(m_window->editPanel());
        XvEdit e;
        e.crop = {40, 20, 240, 136};
        e.size = {480, 480, XvFit::Pad, true};
        m_window->editPanel()->setCrop(e.crop);
        m_window->model()->change(source(0).id, [&](Source &s) { s.edit = e; });
        choose(1);
        choose(0);
        m_window->editPanel()->chooseLogo(clip(QStringLiteral("logo.png")));
        QTRY_COMPARE_WITH_TIMEOUT(m_window->preview()->picture().size(), QSize(480, 480), 10000);
        QTest::qWait(200);
        // The logo is dragged to the lower left
        const XvLogo before = source(0).edit.logo;
        const double w = before.width, h = before.width / 2; // 64 x 32
        const QPoint middle = at(before.x * (1 - w) + w / 2, before.y * (1 - h) + h / 2);
        drag(middle, at(w / 2 + 0.05, 1 - h / 2 - 0.05));
        const XvLogo after = source(0).edit.logo;
        QVERIFY2(qAbs(after.x - 0.05 / (1 - w)) < 0.02 && qAbs(after.y - (1 - 0.05 / (1 - h))) < 0.02, qPrintable(QStringLiteral("%1 %2").arg(after.x).arg(after.y)));
        shot(QStringLiteral("logo"));
        for (QPushButton *b : m_window->editPanel()->findChildren<QPushButton *>())
            if (b->text() == QStringLiteral("Use these edits for all files"))
                b->click();
        QVERIFY(source(1).edit == source(0).edit);

        convert();
        for (int i = 0; i < 2; ++i) {
            QCOMPARE(source(i).state, Source::State::Done);
            QCOMPARE(result(i).tracks[0].width, 480);
            QCOMPARE(result(i).tracks[0].height, 480);
        }
        // The logo is where it was put
        XvPreview p;
        QVERIFY(p.open(source(0).output.toStdString()));
        const XvImage image = p.source(1);
        const int x = int((after.x * (1 - w) + w / 2) * 480), y = int((after.y * (1 - h) + h / 2) * 480);
        const uint8_t *pixel = &image.rgba[size_t(y * 480 + x) * 4];
        QVERIFY2(pixel[0] > 200 && pixel[1] < 60 && pixel[2] > 200, qPrintable(QStringLiteral("%1 %2 %3").arg(pixel[0]).arg(pixel[1]).arg(pixel[2])));
        // The next run does not overwrite
        const QString first = source(0).output;
        convert();
        QVERIFY(source(0).output != first && QFile::exists(first));
        shot(QStringLiteral("done"));
    }

    void merging()
    {
        add({QStringLiteral("a.mp4"), QStringLiteral("c.mkv"), QStringLiteral("b.mp4")});
        m_window->setMode(MainWindow::Join);
        convert();
        QCOMPARE(source(0).state, Source::State::Done);
        QCOMPARE(source(0).output, source(2).output);
        QVERIFY2(qAbs(result(0).duration - 8) < 0.2, qPrintable(QString::number(result(0).duration)));

        m_window->model()->remove({0, 1, 2});
        add({QStringLiteral("a.mp4"), QStringLiteral("song.mp3")});
        m_window->setMode(MainWindow::Combine);
        convert();
        QCOMPARE(result(0).tracks.size(), size_t(3));
    }

    void formats()
    {
        add({QStringLiteral("b.mp4")});
        // Every preset survives the controls unchanged, and the file format too
        for (const XvPreset &p : XvCatalog::presets()) {
            m_window->presetPanel()->choose(QString::fromStdString(p.id));
            QVERIFY2(m_window->encodingPanel()->settings() == p.settings, p.id.c_str());
            QVERIFY2(fromJson(toJson(p.settings)) == p.settings, p.id.c_str());
            QVERIFY2(m_window->presetPanel()->currentName() == QString::fromStdString(p.name), p.id.c_str());
        }
        m_window->presetPanel()->choose(QStringLiteral("mp4-h264"));
        m_window->tabs()->setCurrentWidget(m_window->encodingPanel());
        shot(QStringLiteral("encoding"));
        // Another container brings encoders that it can hold
        const QList<QComboBox *> boxes = m_window->encodingPanel()->findChildren<QComboBox *>();
        QComboBox *container = nullptr;
        for (QComboBox *b : boxes)
            if (b->findData(QStringLiteral("webm")) >= 0)
                container = b;
        QVERIFY(container);
        container->setCurrentIndex(container->findData(QStringLiteral("webm")));
        emit container->activated(container->currentIndex());
        QCOMPARE(m_window->encodingPanel()->settings().container, std::string("webm"));
        QCOMPARE(m_window->encodingPanel()->settings().audio.encoder, std::string("libopus"));
        QVERIFY(m_window->presetPanel()->currentName().contains(QStringLiteral("changed")));
        convert();
        QCOMPARE(source(0).state, Source::State::Done);
        QVERIFY(source(0).output.endsWith(QStringLiteral(".webm")));
        // Many files get a folder
        for (const char *id : {"hls", "jpeg-sequence"}) {
            m_window->presetPanel()->choose(QString::fromLatin1(id));
            convert();
            QCOMPARE(source(0).state, Source::State::Done);
            QVERIFY2(QFileInfo(source(0).output).dir().entryList(QDir::Files).size() >= 2, qPrintable(source(0).output));
        }
        // Search
        auto *tree = m_window->presetPanel()->findChild<QTreeWidget *>();
        m_window->presetPanel()->findChild<QLineEdit *>()->setText(QStringLiteral("dvd"));
        int visible = 0;
        for (int g = 0; g < tree->topLevelItemCount(); ++g)
            for (int i = 0; i < tree->topLevelItem(g)->childCount(); ++i)
                visible += !tree->topLevelItem(g)->child(i)->isHidden();
        QVERIFY2(visible >= 2 && visible < 10, qPrintable(QString::number(visible)));
    }

    void ownPresets()
    {
        const QString file = m_out.filePath(QStringLiteral("presets.json"));
        XvOutputSettings s = XvCatalog::preset("dvd-pal")->settings;
        s.video.options = "a=b:c=\"ü\"";
        {
            PresetStore store(file);
            QVERIFY(store.save(QStringLiteral("Täst"), s) && store.save(QStringLiteral("Other"), {}));
        }
        PresetStore store(file);
        QCOMPARE(store.presets().size(), size_t(2));
        QVERIFY(store.presets()[0].settings == s);
        store.remove(QStringLiteral("user:Täst"));
        QCOMPARE(PresetStore(file).presets().size(), size_t(1));
    }

    void encodings()
    {
        add({QStringLiteral("a.mp4"), QStringLiteral("cyrillic.srt")});
        m_window->tabs()->setCurrentWidget(m_window->tracksPanel());
        TracksPanel *panel = m_window->tracksPanel();
        QVERIFY(!panel->encoding()->isVisible()); // a.mp4 has no subtitles
        choose(1);
        QVERIFY(panel->encoding()->isVisible());
        QVERIFY(!panel->sample().isEmpty() && panel->sample() != QStringLiteral("Привет, мир"));
        const int cyrillic = panel->encoding()->findData(QStringLiteral("windows-1251"));
        QVERIFY(cyrillic > 0);
        panel->encoding()->setCurrentIndex(cyrillic);
        QCOMPARE(panel->sample(), QStringLiteral("Привет, мир"));
        shot(QStringLiteral("encodings"));
        choose(0);
        choose(1); // is remembered
        QCOMPARE(panel->encoding()->currentIndex(), cyrillic);
        m_window->setMode(MainWindow::Combine);
        QString error;
        const std::vector<Task> tasks = m_window->makeTasks(error, false);
        QCOMPARE(tasks.size(), size_t(1));
        QCOMPARE(tasks[0].job.inputs[1].textEncoding, std::string("windows-1251"));
        convert();
        QCOMPARE(source(0).state, Source::State::Done);
        QVERIFY(!source(0).message.contains(QStringLiteral("UTF-8")));
    }

    // Files that tell nothing about their pictures
    void rawVideo()
    {
        const auto make = [&](const QString &name, int width, int height) {
            XvJob job;
            job.inputs.resize(1);
            job.inputs[0].url = clip(QStringLiteral("detail.mp4")).toStdString();
            job.inputs[0].edit.size = {width, height, XvFit::Stretch, true};
            job.output = XvCatalog::preset("yuv")->settings;
            job.outputPath = m_out.filePath(name).toStdString();
            QCOMPARE(XvTranscoder(job).run(), XvResult::Done);
        };
        make(QStringLiteral("named_320x180_50fps.yuv"), 320, 180);
        make(QStringLiteral("plain.yuv"), 640, 360);
        make(QStringLiteral("strange.yuv"), 322, 182);
        TracksPanel *panel = m_window->tracksPanel();
        m_window->tabs()->setCurrentIndex(0);
        m_window->addFiles({clip(QStringLiteral("a.mp4")), m_out.filePath(QStringLiteral("named_320x180_50fps.yuv")), m_out.filePath(QStringLiteral("plain.yuv")),
                            m_out.filePath(QStringLiteral("strange.yuv"))});
        const auto read = [&] {
            return std::none_of(m_window->model()->sources().begin(), m_window->model()->sources().end(), [](const Source &s) { return s.state == Source::State::Reading; });
        };
        QTRY_VERIFY_WITH_TIMEOUT(read(), 20000);
        QCOMPARE(m_window->tabs()->currentIndex(), 0);
        QVERIFY(source(1).raw == (XvRawVideo{320, 180, "yuv420p", 50}));
        QCOMPARE(source(1).info.duration, 3.0);
        QVERIFY(source(2).raw == (XvRawVideo{640, 360, "yuv420p", 25})); // from its content
        QCOMPARE(source(3).state, Source::State::Unreadable);
        QVERIFY(source(3).message.contains(QStringLiteral("Tracks")));

        m_window->tabs()->setCurrentWidget(panel);
        choose(0);
        QVERIFY(!panel->rawWidth()->isVisible());
        choose(3);
        QVERIFY(panel->rawWidth()->isVisible());
        QCOMPARE(panel->rawWidth()->value(), 0);
        panel->rawWidth()->setValue(322);
        QCOMPARE(source(3).state, Source::State::Unreadable); // the height is missing
        QCOMPARE(panel->rawWidth()->value(), 322);
        panel->rawHeight()->setValue(110);
        QTRY_VERIFY_WITH_TIMEOUT(read(), 20000);
        QVERIFY(panel->rawNote().contains(QStringLiteral("does not fit")));
        panel->rawHeight()->setValue(182);
        panel->rawFrameRate()->setValue(29.97);
        QTRY_VERIFY_WITH_TIMEOUT(read(), 20000);
        QCOMPARE(source(3).state, Source::State::Ready);
        QVERIFY(panel->rawNote().contains(QStringLiteral("150")) && !panel->rawNote().contains(QStringLiteral("does not fit")));
        QVERIFY(std::abs(source(3).info.duration - 150 * 1001 / 30000.0) < 0.001);
        QTRY_VERIFY_WITH_TIMEOUT(!source(3).thumbnail.isNull(), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->preview()->picture().isNull(), 10000);
        shot(QStringLiteral("raw"));

        // A crop does not survive another size, but another frame rate
        m_window->editPanel()->setCrop({10, 10, 100, 100});
        QVERIFY(source(3).edit.crop.isSet());
        panel->rawFrameRate()->setValue(50);
        QVERIFY(source(3).edit.crop.isSet());
        QTRY_VERIFY_WITH_TIMEOUT(read(), 20000);
        choose(1);
        QCOMPARE(panel->rawFormat()->currentData().toString(), QStringLiteral("yuv420p"));
        panel->rawFormat()->setCurrentIndex(panel->rawFormat()->findData(QStringLiteral("nv12")));
        QTRY_VERIFY_WITH_TIMEOUT(read(), 20000);
        QCOMPARE(source(1).info.tracks[0].pixelFormat, std::string("nv12"));
        QCOMPARE(source(2).raw.pixelFormat, std::string("yuv420p"));
        panel->rawFormat()->setCurrentIndex(panel->rawFormat()->findData(QStringLiteral("yuv420p")));
        QTRY_VERIFY_WITH_TIMEOUT(read(), 20000);

        // To raw video and to a usual format
        m_window->presetPanel()->choose(QStringLiteral("yuv"));
        convert();
        QCOMPARE(QFileInfo(source(0).output).fileName(), QStringLiteral("a_320x180_25fps_yuv420p.yuv"));
        QCOMPARE(QFileInfo(source(3).output).fileName(), QStringLiteral("strange_100x100_50fps_yuv420p.yuv"));
        QCOMPARE(QFileInfo(source(3).output).size(), qint64(150) * 100 * 100 * 3 / 2);
        QCOMPARE(result(3).raw->width, 100);
        m_window->presetPanel()->choose(QStringLiteral("mp4-h264"));
        convert();
        for (int row = 0; row < 4; ++row)
            QCOMPARE(source(row).state, Source::State::Done);
        QCOMPARE(result(1).tracks[0].width, 320);
        QVERIFY(std::abs(result(1).duration - 3) < 0.05);
        QCOMPARE(result(3).tracks[0].width, 100);

        // One setting for all
        choose(1);
        for (QPushButton *b : panel->findChildren<QPushButton *>())
            if (b->text().contains(QStringLiteral("all raw")))
                b->click();
        QTRY_VERIFY_WITH_TIMEOUT(read(), 20000);
        QCOMPARE(source(2).raw.width, 320);
        QVERIFY(!source(0).raw.isSet());
    }

    // A live stream is recorded until the button is pressed; the next file follows
    void recording()
    {
        QFile file(clip(QStringLiteral("live.ts")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray data = file.readAll();
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            QTcpSocket *client = server.nextPendingConnection();
            client->write("HTTP/1.1 200 OK\r\nContent-Type: video/mp2t\r\nConnection: close\r\n\r\n");
            auto *timer = new QTimer(client);
            auto at = std::make_shared<qsizetype>(0);
            connect(timer, &QTimer::timeout, client, [client, at, &data] {
                if (client->bytesToWrite() > 100000)
                    return;
                const QByteArray part = data.mid(*at, 9400);
                client->write(part);
                *at = (*at + part.size()) % data.size();
            });
            connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
            timer->start(10);
        });
        m_window->addFiles({QStringLiteral("http://127.0.0.1:%1/live.ts").arg(server.serverPort()), clip(QStringLiteral("b.mp4"))});
        QTRY_VERIFY_WITH_TIMEOUT(source(0).state == Source::State::Ready && source(1).state == Source::State::Ready, 30000);
        QCOMPARE(source(0).info.duration, 0.0);
        QSignalSpy finished(m_window->runner(), &JobRunner::finished);
        m_window->start();
        QVERIFY(m_window->finishButton()->isVisible() && !m_window->finishButton()->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(m_window->finishButton()->isEnabled(), 30000);
        QTest::qWait(1500);
        shot(QStringLiteral("recording"));
        QCOMPARE(source(0).state, Source::State::Running);
        m_window->finishButton()->click();
        QTRY_VERIFY_WITH_TIMEOUT(finished.size() == 1, 30000);
        QCOMPARE(source(0).state, Source::State::Done);
        QCOMPARE(source(1).state, Source::State::Done);
        const XvMediaInfo info = result(0);
        QVERIFY2(info.duration > 1 && info.tracks.size() == 2, qPrintable(QString::number(info.duration)));
        QVERIFY(std::abs(result(1).duration - 2) < 0.1);
        QVERIFY(!m_window->finishButton()->isVisible());
    }

    void listening()
    {
        std::string reason;
        if (!XvMidiWorks(&reason))
            QSKIP(reason.c_str());
        add({QStringLiteral("notes.mid"), QStringLiteral("a.mp4"), QStringLiteral("song.mp3")});
        PreviewPanel *preview = m_window->preview();
        TracksPanel *tracks = m_window->tracksPanel();
        m_window->tabs()->setCurrentWidget(tracks);
        QVERIFY(source(0).info.midi && preview->playButton()->isVisible() && preview->slider()->isEnabled());
        QCOMPARE(preview->slider()->value(), 0);
        preview->playButton()->click();
        QTRY_VERIFY_WITH_TIMEOUT(preview->slider()->value() > 500, 15000);
        shot(QStringLiteral("listening"));
        QCOMPARE(preview->player()->state(), XvPlayer::State::Playing);
        preview->playButton()->click();
        QTRY_COMPARE(preview->player()->state(), XvPlayer::State::Paused);
        preview->slider()->setValue(3000);
        QTest::qWait(300);
        preview->playButton()->click();
        QTRY_VERIFY(preview->slider()->value() > 3200);
        QTRY_COMPARE_WITH_TIMEOUT(preview->player()->state(), XvPlayer::State::Stopped, 10000); // the end
        QTRY_COMPARE(preview->slider()->value(), 0);

        // Another file ends it, and a video has no button
        preview->playButton()->click();
        QTRY_VERIFY(preview->slider()->value() > 300);
        choose(1);
        QCOMPARE(preview->player()->state(), XvPlayer::State::Stopped);
        QVERIFY(!preview->playButton()->isVisible());
        choose(2);
        preview->playButton()->click();
        QTRY_VERIFY(preview->slider()->value() > 300);
        preview->stopPlaying();

        // The sound bank
        choose(0);
        const QString included = tracks->bank();
        QVERIFY(!included.isEmpty());
        tracks->chooseSoundFont(clip(QStringLiteral("a.mp4")));
        QVERIFY(tracks->bank().contains(QStringLiteral("a.mp4")) && XvSoundFont().find("a.mp4") == std::string::npos);
        tracks->chooseSoundFont({});
        QCOMPARE(tracks->bank(), included);

        m_window->presetPanel()->choose(QStringLiteral("mp3-320"));
        convert();
        QCOMPARE(source(0).state, Source::State::Done);
        QVERIFY(std::abs(result(0).duration - 5) < 0.2);
    }

    void capturing()
    {
        // FFmpeg plays the devices
        XvDevice camera, voice;
        camera.kind = XvDeviceKind::Camera;
        camera.name = "Test picture";
        camera.id = "lavfi:testsrc2=s=640x360:r=30,realtime";
        voice.kind = XvDeviceKind::Microphone;
        voice.name = "Test tone";
        voice.id = "lavfi:sine=f=440:r=48000:samples_per_frame=480,arealtime";
        RecordDialog dialog;
        dialog.addDevice(camera);
        dialog.addDevice(voice);
        dialog.pictures()->setCurrentIndex(dialog.pictures()->count() - 1);
        QVERIFY(dialog.pictures()->currentText().contains(QStringLiteral("Test picture")));
        dialog.sounds()->item(dialog.sounds()->count() - 1)->setCheckState(Qt::Checked);
        const RecordDialog::Choice c = dialog.choice();
        QVERIFY(XvIsCapture(c.picture.toStdString()) && c.sounds.size() == 1 && !c.minimize && !c.title.isEmpty());
        if (!qEnvironmentVariableIsEmpty("XV_SCREENSHOTS")) {
            dialog.show();
            QTest::qWait(200);
            dialog.grab().save(qEnvironmentVariable("XV_SCREENSHOTS") + QStringLiteral("/dialog.png"));
            dialog.hide();
        }

        m_window->addRecording(c.picture, c.sounds, c.title, false);
        QTRY_COMPARE_WITH_TIMEOUT(source(0).state, Source::State::Ready, 20000);
        QVERIFY(source(0).info.live);
        // It moves, and the list gets a small picture
        PreviewPanel *preview = m_window->preview();
        QTRY_COMPARE_WITH_TIMEOUT(preview->picture().size(), QSize(640, 360), 15000);
        const QImage first = preview->picture();
        QTRY_VERIFY(preview->picture() != first);
        QVERIFY(!source(0).thumbnail.isNull());
        m_window->editPanel()->setCrop({100, 60, 320, 240});
        emit m_window->editPanel()->editChanged(m_window->editPanel()->edit());
        QTRY_COMPARE(preview->picture().size(), QSize(320, 240));

        QSignalSpy finished(m_window->runner(), &JobRunner::finished), pictures(m_window->runner(), &JobRunner::taskPicture);
        m_window->start();
        QTRY_VERIFY_WITH_TIMEOUT(m_window->finishButton()->isEnabled(), 20000);
        QTRY_VERIFY(pictures.size() > 10);
        shot(QStringLiteral("capturing"));
        QCOMPARE(preview->picture().size(), QSize(320, 240));
        m_window->finishButton()->click();
        QTRY_VERIFY_WITH_TIMEOUT(finished.size() == 1, 20000);
        QCOMPARE(source(0).state, Source::State::Done);
        QVERIFY(QFileInfo(source(0).output).fileName().startsWith(QStringLiteral("Recording ")));
        const XvMediaInfo info = result(0);
        QVERIFY2(info.duration > 0.8 && info.tracks.size() == 2 && info.tracks[0].width == 320, qPrintable(QString::number(info.duration)));
        // The preview goes on afterwards
        const QImage before = preview->picture();
        QTRY_VERIFY_WITH_TIMEOUT(preview->picture() != before, 15000);

        // With another one beside it: both are recorded at the same time
        m_window->addRecording(c.sounds.first(), {}, QStringLiteral("Voice"), false);
        QTRY_COMPARE_WITH_TIMEOUT(source(1).state, Source::State::Ready, 20000);
        m_window->start();
        QTRY_VERIFY_WITH_TIMEOUT(source(0).state == Source::State::Running && source(1).state == Source::State::Running, 5000);
        QTest::qWait(1500);
        m_window->finishButton()->click();
        QTRY_VERIFY_WITH_TIMEOUT(finished.size() == 2, 20000);
        QVERIFY(source(0).state == Source::State::Done && source(1).state == Source::State::Done);
        m_window->setMode(MainWindow::Join);
        QString error;
        QVERIFY(m_window->makeTasks(error, false).empty() && !error.isEmpty());
        // Closing with a running camera must not hang
        choose(0);
        QTest::qWait(300);
        QElapsedTimer timer;
        timer.start();
        m_window.reset();
        QVERIFY2(timer.elapsed() < 4000, qPrintable(QString::number(timer.elapsed())));
    }

    void stopping()
    {
        add({QStringLiteral("long.mp4"), QStringLiteral("a.mp4")});
        XvOutputSettings slow = XvCatalog::preset("mp4-h264")->settings;
        slow.video.speed = "placebo";
        m_window->encodingPanel()->setSettings(slow);
        emit m_window->encodingPanel()->changed(slow);
        QSignalSpy finished(m_window->runner(), &JobRunner::finished);
        m_window->start();
        QTRY_COMPARE(source(0).state, Source::State::Running);
        QTest::qWait(700);
        shot(QStringLiteral("running"));
        m_window->runner()->cancel();
        QTRY_VERIFY_WITH_TIMEOUT(finished.size() == 1, 15000);
        QCOMPARE(source(0).state, Source::State::Cancelled);
        QCOMPARE(source(1).state, Source::State::Cancelled);
        // Closing must not hang, neither in the middle of the work nor while a server is silent
        m_window->start();
        QTRY_COMPARE(source(0).state, Source::State::Running);
        m_window.reset();

        QTcpServer silent;
        QVERIFY(silent.listen(QHostAddress::LocalHost));
        init();
        m_window->addFiles({QStringLiteral("http://127.0.0.1:%1/a.mp4").arg(silent.serverPort())});
        QTest::qWait(500);
        QElapsedTimer timer;
        timer.start();
        m_window.reset();
        QVERIFY2(timer.elapsed() < 5000, qPrintable(QString::number(timer.elapsed())));
    }
};

QTEST_MAIN(TestApp)
#include "test_app.moc"
