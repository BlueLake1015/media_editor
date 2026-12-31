#pragma once

#include <XvMedia/XvTranscoder.h>

#include <QElapsedTimer>
#include <QImage>
#include <QObject>

#include <memory>
#include <thread>

struct Task {
    QList<int> sources; // ids; several if they are merged
    XvJob job;
    double duration = 0; // for the overall progress
    bool live = false;   // a recording: does not wait for others, and its picture is shown
    QString createdFolder; // removed again if nothing comes of it
};

// Works through a list of jobs. Encoding a video uses all processors, so videos follow each
// other; sound only needs one, so several files are converted at once.
class JobRunner : public QObject {
    Q_OBJECT
public:
    explicit JobRunner(QObject *parent = nullptr);
    ~JobRunner() override;

    void start(std::vector<Task> tasks);
    void setPaused(bool paused);
    void cancel(); // everything
    // Ends the running tasks where they are and keeps their files; the next ones follow
    void finish();
    bool canFinish() const; // something is being written
    bool isRunning() const { return m_unfinished > 0; }
    bool isPaused() const { return m_paused; }

signals:
    void taskStarted(const QList<int> &sources);
    void taskPicture(const QList<int> &sources, const QImage &image);
    void taskProgress(const QList<int> &sources, double fraction);
    void taskFinished(const QList<int> &sources, XvResult result, const QString &message, const QString &file);
    void progress(double fraction, const QString &text); // of everything
    void finished(int done, int failed);

private:
    struct Running {
        std::unique_ptr<XvTranscoder> transcoder;
        std::thread thread;
        double fraction = 0;
        bool active = false, ended = false;
        bool writing = false, finishing = false;
    };
    void startNext();
    void onProgress(int index, const XvProgress &progress);
    void onEnd(int index, XvResult result);

    std::vector<Task> m_tasks;
    std::vector<Running> m_running;
    int m_next = 0, m_unfinished = 0, m_done = 0, m_failed = 0, m_round = 0;
    bool m_paused = false, m_cancelled = false;
};
