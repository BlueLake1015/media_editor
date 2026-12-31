#include "JobRunner.h"

#include "MediaLoader.h"
#include "Theme.h"

#include <QDir>
#include <QFileInfo>
#include <QThread>

#include <algorithm>
#include <cmath>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

// A long conversion should not be ended by the computer going to sleep
static void keepAwake([[maybe_unused]] bool on)
{
#ifdef Q_OS_WIN
    SetThreadExecutionState(on ? ES_CONTINUOUS | ES_SYSTEM_REQUIRED : ES_CONTINUOUS);
#endif
}

JobRunner::JobRunner(QObject *parent) : QObject(parent) {}

JobRunner::~JobRunner()
{
    m_cancelled = true;
    for (Running &r : m_running)
        if (r.transcoder)
            r.transcoder->cancel();
    for (Running &r : m_running)
        if (r.thread.joinable())
            r.thread.join();
}

void JobRunner::start(std::vector<Task> tasks)
{
    if (isRunning() || tasks.empty())
        return;
    m_tasks = std::move(tasks);
    m_running.clear();
    m_running.resize(m_tasks.size());
    m_next = m_done = m_failed = 0;
    m_unfinished = int(m_tasks.size());
    m_paused = m_cancelled = false;
    ++m_round;
    keepAwake(true);
    startNext();
}

void JobRunner::startNext()
{
    while (m_next < int(m_tasks.size()) && !m_cancelled) {
        const int active = int(std::count_if(m_running.begin(), m_running.end(), [](const Running &r) { return r.active; }));
        const bool soundOnly = m_tasks[size_t(m_next)].job.output.video.encoder == XvNone;
        const int most = soundOnly ? std::clamp(QThread::idealThreadCount() / 2, 1, 8) : 1;
        if (active >= most && !m_tasks[size_t(m_next)].live) // what is recorded cannot wait
            return;
        const int index = m_next++;
        Running &r = m_running[size_t(index)];
        r.transcoder = std::make_unique<XvTranscoder>(m_tasks[size_t(index)].job);
        r.transcoder->setPaused(m_paused);
        r.active = true;
        emit taskStarted(m_tasks[size_t(index)].sources);
        r.thread = std::thread([this, index, round = m_round, transcoder = r.transcoder.get(), live = m_tasks[size_t(index)].live] {
            const auto show = [this, index, round](const XvImage &picture) {
                QMetaObject::invokeMethod(this, [this, index, round, image = toImage(picture, true)] {
                    if (round == m_round)
                        emit taskPicture(m_tasks[size_t(index)].sources, image);
                }, Qt::QueuedConnection);
            };
            const XvResult result = transcoder->run([this, index, round](const XvProgress &p) {
                QMetaObject::invokeMethod(this, [this, index, round, p] {
                    if (round == m_round)
                        onProgress(index, p);
                }, Qt::QueuedConnection);
            }, live ? std::function<void(const XvImage &)>(show) : nullptr);
            QMetaObject::invokeMethod(this, [this, index, round, result] {
                if (round == m_round)
                    onEnd(index, result);
            }, Qt::QueuedConnection);
        });
    }
}

void JobRunner::onProgress(int index, const XvProgress &p)
{
    Running &r = m_running[size_t(index)];
    if (r.ended)
        return;
    r.fraction = std::max(r.fraction, p.fraction);
    r.writing = p.pass == p.passes && p.position > 0;
    emit taskProgress(m_tasks[size_t(index)].sources, r.fraction);

    double all = 0, done = 0;
    for (size_t i = 0; i < m_tasks.size(); ++i) {
        const double weight = std::max(m_tasks[i].duration, 1.0);
        all += weight;
        done += weight * (m_running[i].ended ? 1 : std::clamp(m_running[i].fraction, 0.0, 1.0));
    }
    QStringList facts;
    if (r.finishing)
        facts << tr("Saving");
    if (m_tasks.size() > 1)
        facts << tr("File %1 of %2").arg(std::min(int(m_tasks.size()), m_done + m_failed + 1)).arg(m_tasks.size());
    if (p.passes > 1)
        facts << tr("pass %1 of %2").arg(p.pass).arg(p.passes);
    if (p.fraction < 0 && p.position > 0) // a live stream or something else without a known end
        facts << formatTime(p.position);
    const bool live = m_tasks[size_t(index)].live; // is always as fast as it happens
    if (p.framesPerSecond > 0 && !live)
        facts << tr("%1 fps").arg(p.framesPerSecond, 0, 'f', p.framesPerSecond < 10 ? 1 : 0);
    if (p.speed > 0 && !live)
        facts << tr("%1× speed").arg(p.speed, 0, 'f', p.speed < 10 ? 1 : 0);
    if (p.bytes > 0)
        facts << formatSize(p.bytes);
    if (p.remaining >= 0 && m_tasks.size() == 1)
        facts << tr("%1 left").arg(formatTime(std::ceil(p.remaining)));
    emit progress(p.fraction < 0 && m_tasks.size() == 1 ? -1 : done / all, m_paused ? tr("Paused") : facts.join(QStringLiteral("  ·  ")));
}

void JobRunner::onEnd(int index, XvResult result)
{
    Running &r = m_running[size_t(index)];
    r.thread.join();
    r.active = false;
    r.ended = true;
    --m_unfinished;
    ++(result == XvResult::Done ? m_done : m_failed);
    const Task &task = m_tasks[size_t(index)];
    QString message;
    const QString file = QString::fromStdString(task.job.outputPath);
    if (result == XvResult::Failed) {
        message = QString::fromStdString(r.transcoder->error());
    } else if (result == XvResult::Done) {
        QStringList parts;
        if (const QFileInfo info(file); info.exists() && task.createdFolder.isEmpty())
            parts << formatSize(info.size());
        for (const std::string &w : r.transcoder->warnings())
            parts << QString::fromStdString(w);
        message = parts.join(QStringLiteral(" · "));
    }
    if (result != XvResult::Done && !task.createdFolder.isEmpty())
        QDir(task.createdFolder).removeRecursively(); // was made for this task alone
    r.transcoder.reset();
    emit taskFinished(task.sources, result, message, result == XvResult::Done ? file : QString());

    if (m_cancelled) // what has not begun
        for (; m_next < int(m_tasks.size()); ++m_next, --m_unfinished) {
            const Task &rest = m_tasks[size_t(m_next)];
            if (!rest.createdFolder.isEmpty())
                QDir(rest.createdFolder).removeRecursively();
            emit taskFinished(rest.sources, XvResult::Cancelled, {}, {});
        }
    else
        startNext();
    if (m_unfinished > 0)
        return;
    keepAwake(false);
    emit finished(m_done, m_cancelled ? 0 : m_failed);
}

void JobRunner::setPaused(bool paused)
{
    m_paused = paused;
    for (Running &r : m_running)
        if (r.transcoder)
            r.transcoder->setPaused(paused);
}

bool JobRunner::canFinish() const
{
    return std::any_of(m_running.begin(), m_running.end(), [](const Running &r) { return r.active && r.writing && !r.finishing; });
}

void JobRunner::finish()
{
    if (m_paused)
        setPaused(false);
    for (Running &r : m_running)
        if (r.active && r.writing) {
            r.finishing = true;
            r.transcoder->finish();
        }
}

void JobRunner::cancel()
{
    m_cancelled = true;
    for (Running &r : m_running)
        if (r.transcoder)
            r.transcoder->cancel();
}
